#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <cstdint>
#include <string>
#include <vector>

namespace proto {

constexpr int BASE_PORT = 15555;
constexpr int DEFAULT_TIMEOUT_MS = 2000;

enum class ReqType {
    PING,
    SET,
    GET,
    CREATE,
    RELINK,
    SHUTDOWN,
    SHUTDOWN_TREE,
    UNKNOWN
};

struct RequestMsg {
    uint64_t req_id = 0;
    std::string path;    // "." если адресат достигнут, иначе путь из 'L'/'R'
    ReqType type = ReqType::UNKNOWN;
    int arg_int1 = 0;    // new_id для CREATE или port для RELINK
    int arg_int2 = 0;    // new_port для CREATE
    char side = 'L';     // 'L' или 'R' для CREATE и RELINK
    std::string key;     // ключ словаря для SET и GET
    long long value = 0; // значение для SET
};

enum class RepStatus {
    OK,
    VAL,
    NOTFOUND,
    PID,
    UNAVAIL,
    ERR,
    UNKNOWN
};

struct ReplyMsg {
    uint64_t req_id = 0;
    RepStatus status = RepStatus::UNKNOWN;
    long long num_val = 0; // значение для VAL или pid для PID
    std::string text;      // ключ для NOTFOUND или текст ошибки для ERR
};

// Сериализация и десериализация сообщений
std::string serialize_request(const RequestMsg& req);
bool deserialize_request(const std::string& raw, RequestMsg& out);

std::string serialize_reply(const ReplyMsg& rep);
bool deserialize_reply(const std::string& raw, ReplyMsg& out);

// Функции проверки и разбора входных данных
bool is_valid_key(const std::string& name);
bool parse_int(const std::string& s, int& out);
bool parse_ll(const std::string& s, long long& out);
std::vector<std::string> split_ws(const std::string& line);

} // namespace proto

#endif // PROTOCOL_H
