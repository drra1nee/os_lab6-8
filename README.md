# Лабораторная работа №6-8 (Вариант 41)

Распределённая система асинхронной обработки запросов на C++17 под Windows (Win32 API + ZeroMQ)

## Вариант 41
* **Топология (№4):** идеально сбалансированное бинарное дерево - каждый следующий вычислительный узел добавляется в самое наименьшее левое поддерево (параметр `[parent]` команды `create` игнорируется)
* **Набор команд вычислительных узлов (№2):** локальный целочисленный словарь (`std::map<std::string, long long>`):
  * `exec id name value` - сохранение целочисленного значения по ключу `[A-Za-z0-9]+` (`Ok:<id>`)
  * `exec id name` - чтение значения (`Ok:<id>: <value>` или `Ok:<id>: '<name>' not found`)
* **Проверка доступности узлов (№2):** `ping id` - проверка доступности конкретного узла (`Ok: 1`, `Ok: 0`, `Error: Not found`)
* **Сервер сообщений:** ZeroMQ (`libzmq`, асинхронные сокеты `ZMQ_DEALER` поверх `tcp://127.0.0.1:<port>`)

## Структура проекта
* `include/protocol.h`, `src/protocol.cpp` - протокол обмена сообщениями (`REQ`/`REP`), сериализация и десериализация, валидация ключей и чисел
* `include/zmq_utils.h`, `src/zmq_utils.cpp` - обёртки над ZeroMQ (`zmq_socket`, `zmq_bind`, `zmq_connect`, `zmq_msg_send`, `zmq_msg_recv`, `ZMQ_LINGER=0`)
* `include/topology.h`, `src/topology.cpp` - структура идеально сбалансированного бинарного дерева (Топология 4), расчёт маршрутов (`L`/`R`), планирование вставки и удаления узлов с сохранением связности сети
* `include/win_utils.h`, `src/win_utils.cpp` - примитивы Win32 API (`CreateProcessA`, `WaitForSingleObject`, `CloseHandle`, `GetLastError`, `FormatMessageW`), UTF-8 консоль, журнал с PID/TID
* `src/control.cpp` - управляющий узел (`control.exe`): интерактивный ввод команд, отдельный поток ввода-вывода ZeroMQ (`CreateThread` + `CRITICAL_SECTION` + `CreateEventA`), асинхронная диспетчеризация запросов с таймаутами
* `src/worker.cpp` - вычислительный узел (`worker.exe`): событийный цикл `zmq_poll`, маршрутизация сообщений по дереву, локальный словарь `std::map`, создание дочерних узлов и динамическая перепривязка сокетов (`RELINK`)
* `tests/test_basic.txt`, `tests/test_remove.txt`, `tests/test_errors.txt`, `tests/run_tests.py` - тестовые сценарии (включая проверку отказоустойчивости при принудительном завершении процесса `TerminateProcess` / `taskkill /F /PID`)
* `Makefile` - автоматическая сборка (`mingw32-make`)
* `capture_procmon.ps1` - скрипт захвата журнала Process Monitor и пересборки отчёта
* `report/report.docx` - отчёт по лабораторной работе

## Сборка и запуск

Сборка компилятором GCC / G++ (MSYS2 UCRT64, требуется пакет `mingw-w64-ucrt-x86_64-zeromq`):
```bash
mingw32-make
```

Интерактивный запуск управляющего узла:
```bash
./control.exe
./control.exe -v
```

Запуск тестовых сценариев:
```bash
./control.exe < tests/test_basic.txt
./control.exe < tests/test_remove.txt
./control.exe < tests/test_errors.txt
python tests/run_tests.py
```

Трассировка в Windows (Process Monitor, Sysinternals, от имени администратора):
фильтр `Process Name is control.exe` и `Process Name is worker.exe`, запуск из PowerShell:
```powershell
cmd /c "control.exe -v < tests\test_basic.txt"
```

Очистка:
```bash
mingw32-make clean
```
