#ifndef WIN_UTILS_H
#define WIN_UTILS_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>
#include <vector>

namespace winu {

void init_console_utf8();
std::string format_win32_error(DWORD err_code);
void print_win32_error(const char* context);

// Диагностический вывод в stderr с PID и TID
void set_verbose(bool enabled);
bool is_verbose();
void log_msg(const char* role, const char* fmt, ...);

// Каталог текущего исполняемого файла для поиска worker.exe
std::string get_exe_dir();

// Запуск процесса worker.exe через Win32 CreateProcessA
bool spawn_worker_process(const std::string& worker_exe,
                          int node_id,
                          int port,
                          bool verbose,
                          DWORD& out_pid,
                          HANDLE& out_process,
                          std::string& err_out);

// Неблокирующая очистка дескрипторов завершившихся дочерних процессов
void reap_finished_children(std::vector<HANDLE>& handles);

// Ожидание и закрытие всех дескрипторов дочерних процессов при выходе
void cleanup_children(std::vector<HANDLE>& handles, DWORD wait_ms);

} // namespace winu

#endif // WIN_UTILS_H
