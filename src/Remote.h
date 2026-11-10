#pragma once
// Remote control: a local Unix socket that lets other programs (the MCP connector in
// tools/ds-daw-mcp.py) read and edit the song while the DAW runs.
//
// Socket: $DSDAW_SOCKET, else $XDG_RUNTIME_DIR/ds-daw2.sock, else /tmp/ds-daw2-<uid>.sock; mode 0600.
// Protocol: one command per line, words separated by spaces ("double quotes" for words with
// spaces); every reply is one line of JSON: {"ok":true,...} or {"ok":false,"error":"..."}.
// Commands run on the UI thread (Poll, once per frame), so they see and change the same
// state as the mouse and keyboard. See Remote.cpp for the command list.
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace daw {

class RemoteServer {
public:
    ~RemoteServer();
    bool Start(); // false if the socket cannot be created (another instance running, ...)
    void Stop();
    void Poll();  // UI thread: run queued commands
    static std::string SocketPath();

private:
    struct Request {
        std::string line, reply;
        bool done = false;
    };
    void acceptLoop();
    void serve(int fd);
    std::string handle(const std::string& line); // UI thread

    int listenFd_ = -1;
    std::thread thread_;
    bool running_ = false;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Request*> queue_;
};

RemoteServer& Remote();

} // namespace daw
