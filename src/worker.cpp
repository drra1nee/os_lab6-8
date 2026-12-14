#include "protocol.h"
#include "win_utils.h"
#include "zmq_utils.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

int main(int argc, char* argv[]) {
    winu::init_console_utf8();

    if (argc < 3) {
        std::fprintf(stderr, "Usage: worker.exe <id> <port> [-v]\n");
        return 1;
    }

    int my_id = 0;
    int my_port = 0;
    if (!proto::parse_int(argv[1], my_id) || !proto::parse_int(argv[2], my_port) || my_port <= 0) {
        std::fprintf(stderr, "Invalid worker arguments\n");
        return 1;
    }
    if (argc >= 4 && std::strcmp(argv[3], "-v") == 0) {
        winu::set_verbose(true);
    }

    std::string role = "worker:" + std::to_string(my_id);
    winu::log_msg(role.c_str(), "starting on port %d", my_port);

    void* ctx = zmq_ctx_new();
    if (!ctx) {
        std::fprintf(stderr, "[%s] zmq_ctx_new failed: %s\n", role.c_str(), zmq_strerror(zmq_errno()));
        return 1;
    }

    std::string err;
    void* parent_sock = zmqu::create_dealer_bind(ctx, my_port, err);
    if (!parent_sock) {
        std::fprintf(stderr, "[%s] bind failed: %s\n", role.c_str(), err.c_str());
        zmq_ctx_term(ctx);
        return 1;
    }

    void* left_sock = nullptr;
    void* right_sock = nullptr;
    std::map<std::string, long long> dict;
    std::vector<HANDLE> spawned_children;
    std::string worker_exe = winu::get_exe_dir() + "\\worker.exe";

    bool running = true;
    while (running) {
        winu::reap_finished_children(spawned_children);

        zmq_pollitem_t items[3];
        int n_items = 0;
        items[n_items++] = { parent_sock, 0, ZMQ_POLLIN, 0 };
        int left_idx = -1;
        int right_idx = -1;
        if (left_sock) {
            left_idx = n_items;
            items[n_items++] = { left_sock, 0, ZMQ_POLLIN, 0 };
        }
        if (right_sock) {
            right_idx = n_items;
            items[n_items++] = { right_sock, 0, ZMQ_POLLIN, 0 };
        }

        int rc = zmq_poll(items, n_items, 100);
        if (rc == -1) {
            if (zmq_errno() == EINTR) continue;
            std::fprintf(stderr, "[%s] zmq_poll error: %s\n", role.c_str(), zmq_strerror(zmq_errno()));
            break;
        }
        if (rc == 0) {
            continue;
        }

        // 1 - пересылка ответов от левого потомка вверх родителю
        if (left_idx != -1 && (items[left_idx].revents & ZMQ_POLLIN)) {
            std::string raw;
            while (zmqu::recv_string(left_sock, raw, ZMQ_DONTWAIT, err)) {
                zmqu::send_string(parent_sock, raw, err);
            }
        }

        // 2 - пересылка ответов от правого потомка вверх родителю
        if (right_idx != -1 && (items[right_idx].revents & ZMQ_POLLIN)) {
            std::string raw;
            while (zmqu::recv_string(right_sock, raw, ZMQ_DONTWAIT, err)) {
                zmqu::send_string(parent_sock, raw, err);
            }
        }

        // 3 - обработка запросов от родителя
        if (items[0].revents & ZMQ_POLLIN) {
            std::string raw;
            while (running && zmqu::recv_string(parent_sock, raw, ZMQ_DONTWAIT, err)) {
                proto::RequestMsg req;
                if (!proto::deserialize_request(raw, req)) {
                    continue;
                }

                // Маршрутизация к потомку если путь не равен "."
                if (req.path != "." && !req.path.empty()) {
                    char dir = req.path[0];
                    req.path = (req.path.size() > 1) ? req.path.substr(1) : ".";
                    void* target_sock = (dir == 'L') ? left_sock : right_sock;
                    if (!target_sock) {
                        proto::ReplyMsg rep;
                        rep.req_id = req.req_id;
                        rep.status = proto::RepStatus::UNAVAIL;
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                    } else {
                        zmqu::send_string(target_sock, proto::serialize_request(req), err);
                    }
                    continue;
                }

                // Адресат достигнут - выполняем команду локально
                proto::ReplyMsg rep;
                rep.req_id = req.req_id;

                switch (req.type) {
                    case proto::ReqType::PING:
                        winu::log_msg(role.c_str(), "PING req=%llu", static_cast<unsigned long long>(req.req_id));
                        rep.status = proto::RepStatus::OK;
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        break;

                    case proto::ReqType::SET:
                        dict[req.key] = req.value;
                        winu::log_msg(role.c_str(), "SET %s=%lld", req.key.c_str(), req.value);
                        rep.status = proto::RepStatus::OK;
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        break;

                    case proto::ReqType::GET: {
                        auto it = dict.find(req.key);
                        if (it != dict.end()) {
                            winu::log_msg(role.c_str(), "GET %s -> %lld", req.key.c_str(), it->second);
                            rep.status = proto::RepStatus::VAL;
                            rep.num_val = it->second;
                        } else {
                            winu::log_msg(role.c_str(), "GET %s -> not found", req.key.c_str());
                            rep.status = proto::RepStatus::NOTFOUND;
                            rep.text = req.key;
                        }
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        break;
                    }

                    case proto::ReqType::CREATE: {
                        int child_id = req.arg_int1;
                        int child_port = req.arg_int2;
                        DWORD child_pid = 0;
                        HANDLE child_handle = nullptr;
                        std::string spawn_err;
                        if (!winu::spawn_worker_process(worker_exe, child_id, child_port,
                                                        winu::is_verbose(), child_pid, child_handle, spawn_err)) {
                            rep.status = proto::RepStatus::ERR;
                            rep.text = spawn_err;
                            zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                            break;
                        }
                        spawned_children.push_back(child_handle);

                        void* new_sock = zmqu::create_dealer_connect(ctx, child_port, err);
                        if (!new_sock) {
                            TerminateProcess(child_handle, 1);
                            rep.status = proto::RepStatus::ERR;
                            rep.text = err;
                            zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                            break;
                        }
                        if (req.side == 'L') {
                            zmqu::close_socket(left_sock);
                            left_sock = new_sock;
                        } else {
                            zmqu::close_socket(right_sock);
                            right_sock = new_sock;
                        }
                        winu::log_msg(role.c_str(), "spawned child id=%d pid=%lu side=%c port=%d",
                                      child_id, static_cast<unsigned long>(child_pid), req.side, child_port);
                        rep.status = proto::RepStatus::PID;
                        rep.num_val = static_cast<long long>(child_pid);
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        break;
                    }

                    case proto::ReqType::RELINK: {
                        int new_port = req.arg_int1;
                        void*& slot = (req.side == 'L') ? left_sock : right_sock;
                        zmqu::close_socket(slot);
                        if (new_port > 0) {
                            slot = zmqu::create_dealer_connect(ctx, new_port, err);
                            if (!slot) {
                                rep.status = proto::RepStatus::ERR;
                                rep.text = err;
                                zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                                break;
                            }
                        }
                        winu::log_msg(role.c_str(), "relinked side=%c -> port=%d", req.side, new_port);
                        rep.status = proto::RepStatus::OK;
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        break;
                    }

                    case proto::ReqType::SHUTDOWN:
                        winu::log_msg(role.c_str(), "SHUTDOWN received, exiting");
                        rep.status = proto::RepStatus::OK;
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        Sleep(40);
                        running = false;
                        break;

                    case proto::ReqType::SHUTDOWN_TREE: {
                        winu::log_msg(role.c_str(), "SHUTDOWN_TREE received");
                        proto::RequestMsg fwd;
                        fwd.req_id = 0;
                        fwd.path = ".";
                        fwd.type = proto::ReqType::SHUTDOWN_TREE;
                        std::string fwd_raw = proto::serialize_request(fwd);
                        if (left_sock)  zmqu::send_string(left_sock, fwd_raw, err);
                        if (right_sock) zmqu::send_string(right_sock, fwd_raw, err);
                        Sleep(60);
                        running = false;
                        break;
                    }

                    default:
                        rep.status = proto::RepStatus::ERR;
                        rep.text = "Unknown command";
                        zmqu::send_string(parent_sock, proto::serialize_reply(rep), err);
                        break;
                }
            }
        }
    }

    zmqu::close_socket(left_sock);
    zmqu::close_socket(right_sock);
    zmqu::close_socket(parent_sock);
    zmq_ctx_term(ctx);
    winu::cleanup_children(spawned_children, 500);
    winu::log_msg(role.c_str(), "exited cleanly");
    return 0;
}
