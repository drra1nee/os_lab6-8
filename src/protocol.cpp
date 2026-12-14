#include "protocol.h"

#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <sstream>

namespace proto {

static const char* req_type_to_str(ReqType t) {
    switch (t) {
        case ReqType::PING:          return "PING";
        case ReqType::SET:           return "SET";
        case ReqType::GET:           return "GET";
        case ReqType::CREATE:        return "CREATE";
        case ReqType::RELINK:        return "RELINK";
        case ReqType::SHUTDOWN:      return "SHUTDOWN";
        case ReqType::SHUTDOWN_TREE: return "SHUTDOWN_TREE";
        default:                     return "UNKNOWN";
    }
}

static ReqType str_to_req_type(const std::string& s) {
    if (s == "PING")          return ReqType::PING;
    if (s == "SET")           return ReqType::SET;
    if (s == "GET")           return ReqType::GET;
    if (s == "CREATE")        return ReqType::CREATE;
    if (s == "RELINK")        return ReqType::RELINK;
    if (s == "SHUTDOWN")      return ReqType::SHUTDOWN;
    if (s == "SHUTDOWN_TREE") return ReqType::SHUTDOWN_TREE;
    return ReqType::UNKNOWN;
}

std::string serialize_request(const RequestMsg& req) {
    std::ostringstream oss;
    oss << "REQ " << req.req_id << ' ' << (req.path.empty() ? "." : req.path)
        << ' ' << req_type_to_str(req.type);
    switch (req.type) {
        case ReqType::SET:
            oss << ' ' << req.key << ' ' << req.value;
            break;
        case ReqType::GET:
            oss << ' ' << req.key;
            break;
        case ReqType::CREATE:
            oss << ' ' << req.arg_int1 << ' ' << req.side << ' ' << req.arg_int2;
            break;
        case ReqType::RELINK:
            oss << ' ' << req.side << ' ' << req.arg_int1;
            break;
        default:
            break;
    }
    return oss.str();
}

bool deserialize_request(const std::string& raw, RequestMsg& out) {
    std::istringstream iss(raw);
    std::string tag, cmd;
    if (!(iss >> tag >> out.req_id >> out.path >> cmd) || tag != "REQ") {
        return false;
    }
    out.type = str_to_req_type(cmd);
    switch (out.type) {
        case ReqType::SET:
            return static_cast<bool>(iss >> out.key >> out.value);
        case ReqType::GET:
            return static_cast<bool>(iss >> out.key);
        case ReqType::CREATE:
            return static_cast<bool>(iss >> out.arg_int1 >> out.side >> out.arg_int2);
        case ReqType::RELINK:
            return static_cast<bool>(iss >> out.side >> out.arg_int1);
        case ReqType::PING:
        case ReqType::SHUTDOWN:
        case ReqType::SHUTDOWN_TREE:
            return true;
        default:
            return false;
    }
}

std::string serialize_reply(const ReplyMsg& rep) {
    std::ostringstream oss;
    oss << "REP " << rep.req_id << ' ';
    switch (rep.status) {
        case RepStatus::OK:       oss << "OK"; break;
        case RepStatus::VAL:      oss << "VAL " << rep.num_val; break;
        case RepStatus::NOTFOUND: oss << "NOTFOUND " << rep.text; break;
        case RepStatus::PID:      oss << "PID " << rep.num_val; break;
        case RepStatus::UNAVAIL:  oss << "UNAVAIL"; break;
        case RepStatus::ERR:      oss << "ERR " << rep.text; break;
        default:                  oss << "UNKNOWN"; break;
    }
    return oss.str();
}

bool deserialize_reply(const std::string& raw, ReplyMsg& out) {
    std::istringstream iss(raw);
    std::string tag, st;
    if (!(iss >> tag >> out.req_id >> st) || tag != "REP") {
        return false;
    }
    if (st == "OK") {
        out.status = RepStatus::OK;
        return true;
    }
    if (st == "VAL") {
        out.status = RepStatus::VAL;
        return static_cast<bool>(iss >> out.num_val);
    }
    if (st == "NOTFOUND") {
        out.status = RepStatus::NOTFOUND;
        return static_cast<bool>(iss >> out.text);
    }
    if (st == "PID") {
        out.status = RepStatus::PID;
        return static_cast<bool>(iss >> out.num_val);
    }
    if (st == "UNAVAIL") {
        out.status = RepStatus::UNAVAIL;
        return true;
    }
    if (st == "ERR") {
        out.status = RepStatus::ERR;
        std::getline(iss >> std::ws, out.text);
        return true;
    }
    out.status = RepStatus::UNKNOWN;
    return false;
}

bool is_valid_key(const std::string& name) {
    if (name.empty()) {
        return false;
    }
    for (unsigned char c : name) {
        if (!std::isalnum(c)) {
            return false;
        }
    }
    return true;
}

bool parse_int(const std::string& s, int& out) {
    long long v = 0;
    if (!parse_ll(s, v)) {
        return false;
    }
    if (v < INT_MIN || v > INT_MAX) {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool parse_ll(const std::string& s, long long& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    long long val = std::strtoll(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0') {
        return false;
    }
    out = val;
    return true;
}

std::vector<std::string> split_ws(const std::string& line) {
    std::vector<std::string> tokens;
    std::istringstream iss(line);
    std::string tok;
    while (iss >> tok) {
        tokens.push_back(tok);
    }
    return tokens;
}

} // namespace proto
