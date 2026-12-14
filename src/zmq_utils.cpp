#include "zmq_utils.h"

#include <cstring>

namespace zmqu {

std::string make_endpoint(int port) {
    return "tcp://127.0.0.1:" + std::to_string(port);
}

static bool configure_dealer(void* sock, std::string& err_out) {
    int linger = 0;
    if (zmq_setsockopt(sock, ZMQ_LINGER, &linger, sizeof(linger)) != 0) {
        err_out = zmq_strerror(zmq_errno());
        return false;
    }
    int rcv_hwm = 1000;
    int snd_hwm = 1000;
    if (zmq_setsockopt(sock, ZMQ_RCVHWM, &rcv_hwm, sizeof(rcv_hwm)) != 0 ||
        zmq_setsockopt(sock, ZMQ_SNDHWM, &snd_hwm, sizeof(snd_hwm)) != 0) {
        err_out = zmq_strerror(zmq_errno());
        return false;
    }
    return true;
}

void* create_dealer_bind(void* ctx, int port, std::string& err_out) {
    void* sock = zmq_socket(ctx, ZMQ_DEALER);
    if (!sock) {
        err_out = zmq_strerror(zmq_errno());
        return nullptr;
    }
    if (!configure_dealer(sock, err_out)) {
        zmq_close(sock);
        return nullptr;
    }
    std::string ep = make_endpoint(port);
    if (zmq_bind(sock, ep.c_str()) != 0) {
        err_out = std::string("zmq_bind(") + ep + "): " + zmq_strerror(zmq_errno());
        zmq_close(sock);
        return nullptr;
    }
    return sock;
}

void* create_dealer_connect(void* ctx, int port, std::string& err_out) {
    void* sock = zmq_socket(ctx, ZMQ_DEALER);
    if (!sock) {
        err_out = zmq_strerror(zmq_errno());
        return nullptr;
    }
    if (!configure_dealer(sock, err_out)) {
        zmq_close(sock);
        return nullptr;
    }
    std::string ep = make_endpoint(port);
    if (zmq_connect(sock, ep.c_str()) != 0) {
        err_out = std::string("zmq_connect(") + ep + "): " + zmq_strerror(zmq_errno());
        zmq_close(sock);
        return nullptr;
    }
    return sock;
}

void close_socket(void*& sock) {
    if (sock) {
        int linger = 0;
        zmq_setsockopt(sock, ZMQ_LINGER, &linger, sizeof(linger));
        zmq_close(sock);
        sock = nullptr;
    }
}

bool send_string(void* sock, const std::string& msg, std::string& err_out) {
    if (!sock) {
        err_out = "socket is null";
        return false;
    }
    zmq_msg_t frame;
    if (zmq_msg_init_size(&frame, msg.size()) != 0) {
        err_out = zmq_strerror(zmq_errno());
        return false;
    }
    if (!msg.empty()) {
        std::memcpy(zmq_msg_data(&frame), msg.data(), msg.size());
    }
    int rc = zmq_msg_send(&frame, sock, ZMQ_DONTWAIT);
    if (rc == -1) {
        err_out = zmq_strerror(zmq_errno());
        zmq_msg_close(&frame);
        return false;
    }
    return true;
}

bool recv_string(void* sock, std::string& msg_out, int flags, std::string& err_out) {
    if (!sock) {
        err_out = "socket is null";
        return false;
    }
    zmq_msg_t frame;
    if (zmq_msg_init(&frame) != 0) {
        err_out = zmq_strerror(zmq_errno());
        return false;
    }
    int rc = zmq_msg_recv(&frame, sock, flags);
    if (rc == -1) {
        int e = zmq_errno();
        zmq_msg_close(&frame);
        if (e != EAGAIN) {
            err_out = zmq_strerror(e);
        }
        return false;
    }
    msg_out.assign(static_cast<const char*>(zmq_msg_data(&frame)), zmq_msg_size(&frame));
    zmq_msg_close(&frame);
    return true;
}

} // namespace zmqu
