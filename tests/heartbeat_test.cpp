#include "client_ws.hpp"
#include "server_ws.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std;

typedef SimpleWeb::SocketServer<SimpleWeb::WS> WsServer;
typedef SimpleWeb::SocketClient<SimpleWeb::WS> WsClient;

// Phase 1 heartbeat / session-management tests. Each block runs an isolated server on its own port
// so the scenarios cannot interfere with one another. All timing assertions use generous windows and
// polling loops (rather than exact sleeps) to stay robust against scheduler jitter.
int main() {
  // ---- Test 1: heartbeat keep-alive (both directions) ----
  // Server and client both enable heartbeat. Each side's automatic pong (existing behavior) answers the
  // other's pings, so neither side should ever time out: no premature close and no error.
  {
    WsServer server;
    server.config.port = 8080;
    server.config.heartbeat_interval = 1;
    server.config.pong_timeout = 2;
    server.config.max_missed_pongs = 3;

    atomic<int> server_open(0), server_close(0), server_error(0);
    auto &echo = server.endpoint["^/keepalive/?$"];
    echo.on_open = [&server_open](shared_ptr<WsServer::Connection>) { ++server_open; };
    echo.on_close = [&server_close](shared_ptr<WsServer::Connection>, int, const string &) { ++server_close; };
    echo.on_error = [&server_error](shared_ptr<WsServer::Connection>, const SimpleWeb::error_code &) { ++server_error; };

    thread server_thread([&server]() { server.start(); });
    this_thread::sleep_for(chrono::seconds(1));

    WsClient client("localhost:8080/keepalive");
    client.config.heartbeat_interval = 1;
    client.config.pong_timeout = 2;
    client.config.max_missed_pongs = 3;

    atomic<int> client_open(0), client_close(0), client_error(0);
    atomic<int> client_close_status(0);
    shared_ptr<WsClient::Connection> client_connection;
    mutex connection_mutex;

    client.on_open = [&](shared_ptr<WsClient::Connection> connection) {
      {
        lock_guard<mutex> lock(connection_mutex);
        client_connection = connection;
      }
      ++client_open;
    };
    client.on_close = [&](shared_ptr<WsClient::Connection>, int status, const string &) {
      client_close_status = status;
      ++client_close;
    };
    client.on_error = [&client_error](shared_ptr<WsClient::Connection>, const SimpleWeb::error_code &) { ++client_error; };

    thread client_thread([&client]() { client.start(); });

    // Stay connected through several heartbeat cycles.
    this_thread::sleep_for(chrono::seconds(4));

    // The heartbeat must keep both ends alive.
    assert(client_open == 1);
    assert(server_open == 1);
    assert(client_close == 0);
    assert(server_close == 0);
    assert(client_error == 0);
    assert(server_error == 0);

    // Now close cleanly from the client and confirm a normal (1000) closure on the client side.
    {
      lock_guard<mutex> lock(connection_mutex);
      assert(client_connection);
      client_connection->send_close(1000);
    }

    auto start = chrono::steady_clock::now();
    while(client_close == 0 && chrono::steady_clock::now() - start < chrono::seconds(3))
      this_thread::sleep_for(chrono::milliseconds(20));

    assert(client_close == 1);
    assert(client_close_status == 1000);

    client.stop();
    client_thread.join();
    server.stop();
    server_thread.join();

    cout << "Test 1 (heartbeat keep-alive) passed" << endl;
  }

  // ---- Test 2: dead-peer detection ----
  // A raw TCP peer completes the WebSocket upgrade so the server registers it and starts heartbeating,
  // then deliberately never answers any ping. After max_missed_pongs deadlines the server tears the
  // connection down, which surfaces as a connection error on the server side.
  {
    WsServer server;
    server.config.port = 8081;
    server.config.heartbeat_interval = 1;
    server.config.pong_timeout = 1;
    server.config.max_missed_pongs = 2;

    atomic<int> server_open(0), server_close(0), server_error(0);
    auto &dead = server.endpoint["^/dead/?$"];
    dead.on_open = [&server_open](shared_ptr<WsServer::Connection>) { ++server_open; };
    dead.on_close = [&server_close](shared_ptr<WsServer::Connection>, int, const string &) { ++server_close; };
    dead.on_error = [&server_error](shared_ptr<WsServer::Connection>, const SimpleWeb::error_code &) { ++server_error; };

    thread server_thread([&server]() { server.start(); });
    this_thread::sleep_for(chrono::seconds(1));

    // Raw, unresponsive peer.
    SimpleWeb::asio::io_service ioc;
    SimpleWeb::asio::ip::tcp::socket socket(ioc);
    SimpleWeb::asio::ip::tcp::resolver resolver(ioc);
    SimpleWeb::asio::ip::tcp::resolver::query query("localhost", "8081");
    SimpleWeb::asio::connect(socket, resolver.resolve(query));
    string request =
        "GET /dead HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n"
        "\r\n";
    SimpleWeb::asio::write(socket, SimpleWeb::asio::buffer(request));
    SimpleWeb::asio::streambuf response;
    SimpleWeb::asio::read_until(socket, response, "\r\n\r\n");
    // From here the peer stays silent: it never sends a pong.

    auto start = chrono::steady_clock::now();
    while(server_error == 0 && chrono::steady_clock::now() - start < chrono::seconds(8))
      this_thread::sleep_for(chrono::milliseconds(20));
    auto elapsed_ms = chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now() - start).count();

    assert(server_open == 1);
    assert(server_error >= 1);   // the dead peer is reclaimed via a connection error
    assert(server_close == 0);   // no close handshake completes with an unresponsive peer
    assert(elapsed_ms >= 1000);  // not torn down instantly: at least one pong deadline elapsed

    server.stop();
    server_thread.join();

    cout << "Test 2 (dead-peer detection) passed after " << elapsed_ms << " ms" << endl;
  }

  // ---- Test 3: idle reclamation ----
  // Heartbeat disabled, idle timeout enabled. A silent client is closed by the server with a normal
  // (1000) closure and the reason "idle timeout".
  {
    WsServer server;
    server.config.port = 8082;
    server.config.timeout_idle = 2;

    atomic<int> server_close(0);
    auto &idle = server.endpoint["^/idle/?$"];
    idle.on_close = [&server_close](shared_ptr<WsServer::Connection>, int, const string &) { ++server_close; };
    idle.on_error = [](shared_ptr<WsServer::Connection>, const SimpleWeb::error_code &) { assert(false); };

    thread server_thread([&server]() { server.start(); });
    this_thread::sleep_for(chrono::seconds(1));

    WsClient client("localhost:8082/idle");

    atomic<int> client_close(0);
    atomic<int> client_status(0);
    atomic<bool> opened(false);
    string client_reason;
    mutex reason_mutex;

    client.on_open = [&opened](shared_ptr<WsClient::Connection>) { opened = true; };
    client.on_close = [&](shared_ptr<WsClient::Connection>, int status, const string &reason) {
      client_status = status;
      {
        lock_guard<mutex> lock(reason_mutex);
        client_reason = reason;
      }
      ++client_close;
    };
    client.on_error = [](shared_ptr<WsClient::Connection>, const SimpleWeb::error_code &) { assert(false); };

    thread client_thread([&client]() { client.start(); });

    auto start = chrono::steady_clock::now();
    while(client_close == 0 && chrono::steady_clock::now() - start < chrono::seconds(8))
      this_thread::sleep_for(chrono::milliseconds(20));

    assert(opened);
    assert(client_close == 1);
    assert(client_status == 1000);
    {
      lock_guard<mutex> lock(reason_mutex);
      assert(client_reason == "idle timeout");
    }

    client.stop();
    client_thread.join();
    server.stop();
    server_thread.join();

    cout << "Test 3 (idle reclamation) passed" << endl;
  }

  // ---- Test 4: graceful shutdown ----
  // Several clients connect, then stop_gracefully() performs a close handshake on each (status 1001)
  // and drains within the timeout. Every client observes a 1001 closure; none sees an error.
  {
    WsServer server;
    server.config.port = 8083;

    atomic<int> server_open(0), server_close(0);
    auto &ep = server.endpoint["^/graceful/?$"];
    ep.on_open = [&server_open](shared_ptr<WsServer::Connection>) { ++server_open; };
    ep.on_close = [&server_close](shared_ptr<WsServer::Connection>, int, const string &) { ++server_close; };

    thread server_thread([&server]() { server.start(); });
    this_thread::sleep_for(chrono::seconds(1));

    const int N = 3;
    vector<unique_ptr<WsClient>> clients;
    vector<thread> client_threads;
    atomic<int> client_open(0), client_closed(0), client_1001(0), client_error(0);

    for(int i = 0; i < N; ++i) {
      clients.emplace_back(new WsClient("localhost:8083/graceful"));
      auto *c = clients.back().get();
      c->on_open = [&client_open](shared_ptr<WsClient::Connection>) { ++client_open; };
      c->on_close = [&client_closed, &client_1001](shared_ptr<WsClient::Connection>, int status, const string &) {
        if(status == 1001)
          ++client_1001;
        ++client_closed;
      };
      c->on_error = [&client_error](shared_ptr<WsClient::Connection>, const SimpleWeb::error_code &) { ++client_error; };
      client_threads.emplace_back([c]() { c->start(); });
    }

    // Wait until all clients are connected.
    auto start = chrono::steady_clock::now();
    while(client_open < N && chrono::steady_clock::now() - start < chrono::seconds(5))
      this_thread::sleep_for(chrono::milliseconds(20));
    assert(client_open == N);
    assert(server_open == N);

    // Graceful shutdown with a 3-second drain budget.
    server.stop_gracefully(1001, "going away", 3);

    start = chrono::steady_clock::now();
    while(client_closed < N && chrono::steady_clock::now() - start < chrono::seconds(5))
      this_thread::sleep_for(chrono::milliseconds(20));

    assert(client_closed == N);
    assert(client_1001 == N);
    assert(client_error == 0);

    for(auto &c : clients)
      c->stop();
    for(auto &t : client_threads)
      t.join();
    server_thread.join();

    assert(server_close == N);

    cout << "Test 4 (graceful shutdown) passed" << endl;
  }

  cout << "All heartbeat tests passed" << endl;
}
