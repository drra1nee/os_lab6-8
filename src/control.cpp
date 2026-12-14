#include "protocol.h"
#include "topology.h"
#include "win_utils.h"
#include "zmq_utils.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <map>
#include <queue>
#include <string>
#include <vector>

namespace {

enum class AsyncKind {
    NONE,
    EXEC_SET,
    EXEC_GET,
    PING
};

struct SyncWaiter {
    HANDLE event = nullptr;
    bool completed = false;
    bool timed_out = false;
    proto::ReplyMsg reply;
};

struct PendingEntry {
    uint64_t req_id = 0;
    ULONGLONG deadline_ms = 0;
    bool is_sync = false;
    SyncWaiter* sync = nullptr;
    AsyncKind async_kind = AsyncKind::NONE;
    int node_id = 0;
};

enum class OutTaskType {
    SEND_REQ,
    RECONNECT_ROOT,
    STOP
};

struct OutTask {
    OutTaskType type = OutTaskType::STOP;
    proto::RequestMsg req;
    int new_port = 0;
    bool is_sync = false;
    SyncWaiter* sync = nullptr;
    AsyncKind async_kind = AsyncKind::NONE;
    int node_id = 0;
    DWORD timeout_ms = proto::DEFAULT_TIMEOUT_MS;
};

class ControlMessenger {
public:
    ControlMessenger() : next_req_id_(1), async_inflight_(0) {
        InitializeCriticalSection(&cs_);
        InitializeCriticalSection(&out_cs_);
    }

    ~ControlMessenger() {
        stop();
        DeleteCriticalSection(&out_cs_);
        DeleteCriticalSection(&cs_);
    }

    void print_out(const char* fmt, ...) {
        EnterCriticalSection(&out_cs_);
        va_list args;
        va_start(args, fmt);
        std::vprintf(fmt, args);
        va_end(args);
        std::fflush(stdout);
        LeaveCriticalSection(&out_cs_);
    }

    bool start() {
        ctx_ = zmq_ctx_new();
        if (!ctx_) {
            std::fprintf(stderr, "zmq_ctx_new failed: %s\n", zmq_strerror(zmq_errno()));
            return false;
        }
        io_thread_ = CreateThread(nullptr, 0, io_thread_entry, this, 0, &io_tid_);
        if (!io_thread_) {
            winu::print_win32_error("CreateThread(io_thread)");
            zmq_ctx_term(ctx_);
            ctx_ = nullptr;
            return false;
        }
        return true;
    }

    void stop() {
        if (io_thread_) {
            OutTask t;
            t.type = OutTaskType::STOP;
            push_task(t);
            WaitForSingleObject(io_thread_, INFINITE);
            CloseHandle(io_thread_);
            io_thread_ = nullptr;
        }
        if (ctx_) {
            zmq_ctx_term(ctx_);
            ctx_ = nullptr;
        }
    }

    bool reconnect_root(int new_port) {
        SyncWaiter waiter;
        waiter.event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        if (!waiter.event) {
            winu::print_win32_error("CreateEventA");
            return false;
        }
        OutTask t;
        t.type = OutTaskType::RECONNECT_ROOT;
        t.new_port = new_port;
        t.is_sync = true;
        t.sync = &waiter;
        push_task(t);
        WaitForSingleObject(waiter.event, INFINITE);
        CloseHandle(waiter.event);
        return waiter.completed && !waiter.timed_out;
    }

    bool send_sync(proto::RequestMsg req, proto::ReplyMsg& reply_out, DWORD timeout_ms = proto::DEFAULT_TIMEOUT_MS) {
        SyncWaiter waiter;
        waiter.event = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        if (!waiter.event) {
            winu::print_win32_error("CreateEventA");
            return false;
        }
        req.req_id = next_req_id_.fetch_add(1);

        OutTask t;
        t.type = OutTaskType::SEND_REQ;
        t.req = req;
        t.is_sync = true;
        t.sync = &waiter;
        t.timeout_ms = timeout_ms;
        push_task(t);

        WaitForSingleObject(waiter.event, INFINITE);
        CloseHandle(waiter.event);
        if (waiter.timed_out || !waiter.completed) {
            return false;
        }
        reply_out = waiter.reply;
        return true;
    }

    void send_async(proto::RequestMsg req, AsyncKind kind, int node_id,
                    DWORD timeout_ms = proto::DEFAULT_TIMEOUT_MS) {
        req.req_id = next_req_id_.fetch_add(1);
        async_inflight_.fetch_add(1);

        OutTask t;
        t.type = OutTaskType::SEND_REQ;
        t.req = req;
        t.is_sync = false;
        t.async_kind = kind;
        t.node_id = node_id;
        t.timeout_ms = timeout_ms;
        push_task(t);
    }

    void send_fire_and_forget(proto::RequestMsg req) {
        req.req_id = 0;
        OutTask t;
        t.type = OutTaskType::SEND_REQ;
        t.req = req;
        t.is_sync = false;
        t.async_kind = AsyncKind::NONE;
        push_task(t);
    }

    void wait_async_drain(DWORD max_wait_ms) {
        ULONGLONG start = GetTickCount64();
        while (async_inflight_.load() > 0 && (GetTickCount64() - start) < max_wait_ms) {
            Sleep(25);
        }
    }

private:
    void* ctx_ = nullptr;
    void* root_sock_ = nullptr;
    HANDLE io_thread_ = nullptr;
    DWORD io_tid_ = 0;

    CRITICAL_SECTION cs_;
    CRITICAL_SECTION out_cs_;
    std::queue<OutTask> out_queue_;
    std::atomic<uint64_t> next_req_id_;
    std::atomic<int> async_inflight_;

    void push_task(const OutTask& t) {
        EnterCriticalSection(&cs_);
        out_queue_.push(t);
        LeaveCriticalSection(&cs_);
    }

    static DWORD WINAPI io_thread_entry(LPVOID param) {
        static_cast<ControlMessenger*>(param)->io_loop();
        return 0;
    }

    void emit_async_reply(const PendingEntry& p, const proto::ReplyMsg* rep) {
        if (p.async_kind == AsyncKind::PING) {
            bool ok = (rep != nullptr && rep->status == proto::RepStatus::OK);
            print_out("Ok: %d\n", ok ? 1 : 0);
        } else if (p.async_kind == AsyncKind::EXEC_SET) {
            if (!rep || rep->status == proto::RepStatus::UNAVAIL) {
                print_out("Error:%d: Node is unavailable\n", p.node_id);
            } else if (rep->status == proto::RepStatus::OK) {
                print_out("Ok:%d\n", p.node_id);
            } else {
                print_out("Error:%d: %s\n", p.node_id, rep->text.c_str());
            }
        } else if (p.async_kind == AsyncKind::EXEC_GET) {
            if (!rep || rep->status == proto::RepStatus::UNAVAIL) {
                print_out("Error:%d: Node is unavailable\n", p.node_id);
            } else if (rep->status == proto::RepStatus::VAL) {
                print_out("Ok:%d: %lld\n", p.node_id, rep->num_val);
            } else if (rep->status == proto::RepStatus::NOTFOUND) {
                print_out("Ok:%d: '%s' not found\n", p.node_id, rep->text.c_str());
            } else {
                print_out("Error:%d: %s\n", p.node_id, rep->text.c_str());
            }
        }
        async_inflight_.fetch_sub(1);
    }

    void io_loop() {
        winu::log_msg("control-io", "I/O thread started");
        std::map<uint64_t, PendingEntry> pending;
        std::string err;
        bool running = true;

        while (running) {
            // 1 - обработка очереди исходящих задач
            std::queue<OutTask> local_q;
            EnterCriticalSection(&cs_);
            std::swap(local_q, out_queue_);
            LeaveCriticalSection(&cs_);

            while (!local_q.empty()) {
                OutTask t = std::move(local_q.front());
                local_q.pop();

                if (t.type == OutTaskType::STOP) {
                    running = false;
                    break;
                } else if (t.type == OutTaskType::RECONNECT_ROOT) {
                    zmqu::close_socket(root_sock_);
                    bool ok = true;
                    if (t.new_port > 0) {
                        root_sock_ = zmqu::create_dealer_connect(ctx_, t.new_port, err);
                        ok = (root_sock_ != nullptr);
                    }
                    if (t.sync) {
                        t.sync->completed = ok;
                        t.sync->timed_out = !ok;
                        SetEvent(t.sync->event);
                    }
                } else if (t.type == OutTaskType::SEND_REQ) {
                    if (!root_sock_) {
                        if (t.is_sync && t.sync) {
                            t.sync->timed_out = true;
                            SetEvent(t.sync->event);
                        } else if (t.async_kind != AsyncKind::NONE) {
                            PendingEntry p;
                            p.async_kind = t.async_kind;
                            p.node_id = t.node_id;
                            emit_async_reply(p, nullptr);
                        }
                        continue;
                    }
                    std::string raw = proto::serialize_request(t.req);
                    if (!zmqu::send_string(root_sock_, raw, err)) {
                        winu::log_msg("control-io", "send_string failed: %s", err.c_str());
                        if (t.is_sync && t.sync) {
                            t.sync->timed_out = true;
                            SetEvent(t.sync->event);
                        } else if (t.async_kind != AsyncKind::NONE) {
                            PendingEntry p;
                            p.async_kind = t.async_kind;
                            p.node_id = t.node_id;
                            emit_async_reply(p, nullptr);
                        }
                        continue;
                    }

                    if (t.req.req_id != 0) {
                        PendingEntry p;
                        p.req_id = t.req.req_id;
                        p.deadline_ms = GetTickCount64() + t.timeout_ms;
                        p.is_sync = t.is_sync;
                        p.sync = t.sync;
                        p.async_kind = t.async_kind;
                        p.node_id = t.node_id;
                        pending[p.req_id] = p;
                    }
                }
            }

            if (!running) break;

            // 2 - опрос сокета корневого узла для приёма ответов
            if (root_sock_) {
                zmq_pollitem_t item = { root_sock_, 0, ZMQ_POLLIN, 0 };
                int rc = zmq_poll(&item, 1, 20);
                if (rc > 0 && (item.revents & ZMQ_POLLIN)) {
                    std::string raw;
                    while (zmqu::recv_string(root_sock_, raw, ZMQ_DONTWAIT, err)) {
                        proto::ReplyMsg rep;
                        if (!proto::deserialize_reply(raw, rep)) {
                            continue;
                        }
                        auto it = pending.find(rep.req_id);
                        if (it == pending.end()) {
                            continue;
                        }
                        PendingEntry p = it->second;
                        pending.erase(it);

                        if (p.is_sync && p.sync) {
                            p.sync->reply = rep;
                            p.sync->completed = true;
                            p.sync->timed_out = false;
                            SetEvent(p.sync->event);
                        } else if (p.async_kind != AsyncKind::NONE) {
                            emit_async_reply(p, &rep);
                        }
                    }
                }
            } else {
                Sleep(20);
            }

            // 3 - проверка таймаутов ожидающих запросов
            ULONGLONG now = GetTickCount64();
            for (auto it = pending.begin(); it != pending.end(); ) {
                if (now >= it->second.deadline_ms) {
                    PendingEntry p = it->second;
                    it = pending.erase(it);
                    if (p.is_sync && p.sync) {
                        p.sync->timed_out = true;
                        SetEvent(p.sync->event);
                    } else if (p.async_kind != AsyncKind::NONE) {
                        emit_async_reply(p, nullptr);
                    }
                } else {
                    ++it;
                }
            }
        }

        // Завершение всех оставшихся ожидающих запросов при остановке потока
        for (auto& kv : pending) {
            if (kv.second.is_sync && kv.second.sync) {
                kv.second.sync->timed_out = true;
                SetEvent(kv.second.sync->event);
            } else if (kv.second.async_kind != AsyncKind::NONE) {
                async_inflight_.fetch_sub(1);
            }
        }
        zmqu::close_socket(root_sock_);
        winu::log_msg("control-io", "I/O thread stopped");
    }
};

} // namespace

int main(int argc, char* argv[]) {
    winu::init_console_utf8();

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "-v") == 0) {
            winu::set_verbose(true);
        }
    }

    winu::log_msg("control", "starting control node");

    ControlMessenger messenger;
    if (!messenger.start()) {
        return 1;
    }

    BalancedTopology topology;
    std::vector<HANDLE> direct_children;
    std::string worker_exe = winu::get_exe_dir() + "\\worker.exe";
    int next_port = proto::BASE_PORT;

    std::string line;
    while (std::getline(std::cin, line)) {
        winu::reap_finished_children(direct_children);
        auto tokens = proto::split_ws(line);
        if (tokens.empty()) {
            continue;
        }

        const std::string& cmd = tokens[0];

        if (cmd == "exit" || cmd == "quit") {
            break;
        }

        if (cmd == "create") {
            if (tokens.size() < 2 || tokens.size() > 3) {
                messenger.print_out("Error: Invalid arguments\n");
                continue;
            }
            int new_id = 0;
            if (!proto::parse_int(tokens[1], new_id)) {
                messenger.print_out("Error: Invalid node id\n");
                continue;
            }
            // Топология 4 игнорирует необязательный параметр parent
            if (topology.exists(new_id)) {
                messenger.print_out("Error: Already exists\n");
                continue;
            }

            InsertPlan plan = topology.plan_insert();
            int port = next_port++;

            if (plan.is_root) {
                DWORD pid = 0;
                HANDLE hproc = nullptr;
                std::string err;
                if (!winu::spawn_worker_process(worker_exe, new_id, port,
                                                winu::is_verbose(), pid, hproc, err)) {
                    messenger.print_out("Error: %s\n", err.c_str());
                    continue;
                }
                direct_children.push_back(hproc);

                if (!messenger.reconnect_root(port)) {
                    TerminateProcess(hproc, 1);
                    messenger.reconnect_root(0);
                    messenger.print_out("Error: Failed to connect to root worker\n");
                    continue;
                }

                // Ожидание готовности корневого узла через PING
                proto::RequestMsg ping_req;
                ping_req.path = ".";
                ping_req.type = proto::ReqType::PING;
                proto::ReplyMsg ping_rep;
                bool ready = false;
                for (int attempt = 0; attempt < 5; ++attempt) {
                    if (messenger.send_sync(ping_req, ping_rep, 500) &&
                        ping_rep.status == proto::RepStatus::OK) {
                        ready = true;
                        break;
                    }
                    Sleep(50);
                }
                if (!ready) {
                    TerminateProcess(hproc, 1);
                    messenger.reconnect_root(0);
                    messenger.print_out("Error: Root worker did not respond\n");
                    continue;
                }

                topology.commit_insert(new_id, static_cast<unsigned long>(pid), port, plan);
                winu::log_msg("control", "created root id=%d pid=%lu port=%d",
                              new_id, static_cast<unsigned long>(pid), port);
                messenger.print_out("Ok: %lu\n", static_cast<unsigned long>(pid));
            } else {
                proto::RequestMsg req;
                req.path = plan.parent_path;
                req.type = proto::ReqType::CREATE;
                req.arg_int1 = new_id;
                req.side = plan.side;
                req.arg_int2 = port;

                proto::ReplyMsg rep;
                if (!messenger.send_sync(req, rep, proto::DEFAULT_TIMEOUT_MS) ||
                    rep.status == proto::RepStatus::UNAVAIL) {
                    messenger.print_out("Error: Parent is unavailable\n");
                    continue;
                }
                if (rep.status != proto::RepStatus::PID) {
                    messenger.print_out("Error: %s\n", rep.text.empty() ? "Create failed" : rep.text.c_str());
                    continue;
                }

                unsigned long pid = static_cast<unsigned long>(rep.num_val);
                topology.commit_insert(new_id, pid, port, plan);

                // Проверка готовности нового дочернего узла перед следующими командами
                std::string new_path;
                if (topology.get_path(new_id, new_path)) {
                    proto::RequestMsg ping_req;
                    ping_req.path = new_path;
                    ping_req.type = proto::ReqType::PING;
                    proto::ReplyMsg ping_rep;
                    for (int attempt = 0; attempt < 4; ++attempt) {
                        if (messenger.send_sync(ping_req, ping_rep, 400) &&
                            ping_rep.status == proto::RepStatus::OK) {
                            break;
                        }
                        Sleep(40);
                    }
                }

                winu::log_msg("control", "created id=%d pid=%lu under parent=%d side=%c port=%d",
                              new_id, pid, plan.parent_id, plan.side, port);
                messenger.print_out("Ok: %lu\n", pid);
            }
        } else if (cmd == "remove") {
            if (tokens.size() != 2) {
                messenger.print_out("Error: Invalid arguments\n");
                continue;
            }
            int id = 0;
            if (!proto::parse_int(tokens[1], id)) {
                messenger.print_out("Error: Invalid node id\n");
                continue;
            }
            if (!topology.exists(id)) {
                messenger.print_out("Error: Not found\n");
                continue;
            }

            // Ожидание завершения активных асинхронных запросов перед изменением дерева
            messenger.wait_async_drain(proto::DEFAULT_TIMEOUT_MS);

            RemovePlan plan = topology.plan_remove(id);

            // Проверка доступности удаляемого узла через дерево
            proto::RequestMsg ping_req;
            ping_req.path = plan.target_path;
            ping_req.type = proto::ReqType::PING;
            proto::ReplyMsg ping_rep;
            if (!messenger.send_sync(ping_req, ping_rep, proto::DEFAULT_TIMEOUT_MS) ||
                ping_rep.status != proto::RepStatus::OK) {
                messenger.print_out("Error: Node is unavailable\n");
                continue;
            }

            // Если у узла два потомка, заранее проверяем доступность замещающего листа
            if (plan.has_replacement && plan.post_steps.size() > 1) {
                proto::RequestMsg rep_ping;
                rep_ping.path = plan.replacement_path;
                rep_ping.type = proto::ReqType::PING;
                proto::ReplyMsg rep_pong;
                if (!messenger.send_sync(rep_ping, rep_pong, proto::DEFAULT_TIMEOUT_MS) ||
                    rep_pong.status != proto::RepStatus::OK) {
                    messenger.print_out("Error: Replacement node is unavailable\n");
                    continue;
                }
            }

            // Шаги перепривязки до завершения удаляемого узла
            bool relink_ok = true;
            for (const auto& step : plan.pre_steps) {
                proto::RequestMsg rreq;
                rreq.path = step.target_path;
                rreq.type = proto::ReqType::RELINK;
                rreq.side = step.side;
                rreq.arg_int1 = step.new_port;
                proto::ReplyMsg rrep;
                if (!messenger.send_sync(rreq, rrep, proto::DEFAULT_TIMEOUT_MS) ||
                    rrep.status != proto::RepStatus::OK) {
                    relink_ok = false;
                    break;
                }
            }
            if (!relink_ok) {
                messenger.print_out("Error: Node is unavailable\n");
                continue;
            }

            // Корректное завершение удаляемого узла
            proto::RequestMsg sd_req;
            sd_req.path = plan.target_path;
            sd_req.type = proto::ReqType::SHUTDOWN;
            proto::ReplyMsg sd_rep;
            if (!messenger.send_sync(sd_req, sd_rep, proto::DEFAULT_TIMEOUT_MS)) {
                winu::log_msg("control", "warning: SHUTDOWN timeout for id=%d", id);
            }
            Sleep(60);

            // Шаги перепривязки после завершения удаляемого узла
            for (const auto& step : plan.post_steps) {
                if (step.is_control_root) {
                    if (!messenger.reconnect_root(step.new_port)) {
                        winu::log_msg("control", "warning: reconnect_root(%d) failed", step.new_port);
                    }
                } else {
                    proto::RequestMsg rreq;
                    rreq.path = step.target_path;
                    rreq.type = proto::ReqType::RELINK;
                    rreq.side = step.side;
                    rreq.arg_int1 = step.new_port;
                    proto::ReplyMsg rrep;
                    if (!messenger.send_sync(rreq, rrep, proto::DEFAULT_TIMEOUT_MS) ||
                        rrep.status != proto::RepStatus::OK) {
                        winu::log_msg("control", "warning: post-relink failed on node=%d", step.target_node_id);
                    }
                }
            }

            topology.commit_remove(id, plan);
            winu::log_msg("control", "removed node id=%d", id);
            messenger.print_out("Ok\n");
        } else if (cmd == "exec") {
            if (tokens.size() < 3 || tokens.size() > 4) {
                messenger.print_out("Error: Invalid arguments\n");
                continue;
            }
            int id = 0;
            if (!proto::parse_int(tokens[1], id)) {
                messenger.print_out("Error: Invalid node id\n");
                continue;
            }
            std::string path;
            if (!topology.get_path(id, path)) {
                messenger.print_out("Error:%d: Not found\n", id);
                continue;
            }
            const std::string& key = tokens[2];
            if (!proto::is_valid_key(key)) {
                messenger.print_out("Error:%d: Invalid key\n", id);
                continue;
            }

            proto::RequestMsg req;
            req.path = path;
            req.key = key;

            if (tokens.size() == 4) {
                long long val = 0;
                if (!proto::parse_ll(tokens[3], val)) {
                    messenger.print_out("Error:%d: Invalid value\n", id);
                    continue;
                }
                req.type = proto::ReqType::SET;
                req.value = val;
                messenger.send_async(req, AsyncKind::EXEC_SET, id);
            } else {
                req.type = proto::ReqType::GET;
                messenger.send_async(req, AsyncKind::EXEC_GET, id);
            }
        } else if (cmd == "ping") {
            if (tokens.size() != 2) {
                messenger.print_out("Error: Invalid arguments\n");
                continue;
            }
            int id = 0;
            if (!proto::parse_int(tokens[1], id)) {
                messenger.print_out("Error: Invalid node id\n");
                continue;
            }
            std::string path;
            if (!topology.get_path(id, path)) {
                messenger.print_out("Error: Not found\n");
                continue;
            }
            proto::RequestMsg req;
            req.path = path;
            req.type = proto::ReqType::PING;
            messenger.send_async(req, AsyncKind::PING, id);
        } else {
            messenger.print_out("Error: Unknown command\n");
        }
    }

    // Ожидание завершения оставшихся асинхронных запросов перед выходом
    messenger.wait_async_drain(3000);

    // Корректное завершение всего дерева вычислительных узлов без процессов-сирот
    if (!topology.empty()) {
        proto::RequestMsg sd;
        sd.path = ".";
        sd.type = proto::ReqType::SHUTDOWN_TREE;
        messenger.send_fire_and_forget(sd);
        Sleep(120);
    }

    messenger.stop();
    winu::cleanup_children(direct_children, 1000);
    winu::log_msg("control", "exited cleanly");
    return 0;
}
