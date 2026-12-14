#ifndef ZMQ_UTILS_H
#define ZMQ_UTILS_H

#include <string>
#include <zmq.h>

namespace zmqu {

std::string make_endpoint(int port);

void* create_dealer_bind(void* ctx, int port, std::string& err_out);
void* create_dealer_connect(void* ctx, int port, std::string& err_out);
void close_socket(void*& sock);

bool send_string(void* sock, const std::string& msg, std::string& err_out);
bool recv_string(void* sock, std::string& msg_out, int flags, std::string& err_out);

} // namespace zmqu

#endif // ZMQ_UTILS_H
