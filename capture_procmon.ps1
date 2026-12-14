# Скрипт автоматического сбора журнала Process Monitor (запускать от имени администратора)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Test-Path ".\control.exe") -or -not (Test-Path ".\worker.exe")) {
    Write-Host "Сборка проекта (mingw32-make)..."
    mingw32-make
}

$procmon = "C:\os_lab\tools\procmon\Procmon64.exe"
$pml = Join-Path $PSScriptRoot "procmon.PML"
$csv = Join-Path $PSScriptRoot "procmon.CSV"

if (-not (Test-Path $procmon)) {
    Write-Error "Process Monitor не найден по пути: $procmon"
}

Remove-Item -Force -ErrorAction SilentlyContinue $pml, $csv

Write-Host "1. Запуск Process Monitor..."
Start-Process -FilePath $procmon -ArgumentList "/BackingFile `"$pml`" /AcceptEula /Quiet /Minimized"
Start-Sleep -Seconds 3

Write-Host "2. Выполнение .\control.exe -v < tests\test_basic.txt..."
cmd /c ".\control.exe -v < tests\test_basic.txt"
Start-Sleep -Seconds 1

Write-Host "3. Остановка Process Monitor и экспорт в procmon.CSV..."
Start-Process -FilePath $procmon -ArgumentList "/Terminate" -Wait
Start-Process -FilePath $procmon -ArgumentList "/OpenLog `"$pml`" /SaveAs `"$csv`" /AcceptEula /Quiet" -Wait

Write-Host "4. Фильтрация ключевых событий для control.exe и worker.exe..."
python -c "
import csv
keep_ops = {
    'Process Start', 'Process Create', 'Process Exit',
    'Thread Create', 'Thread Exit',
    'TCP Connect', 'TCP Accept', 'TCP Send', 'TCP Receive', 'TCP Disconnect', 'TCP Reconnect',
}
rows = []
seen_procs = set()
with open(r'$csv', encoding='utf-8-sig', newline='') as f:
    reader = csv.reader(f)
    header = next(reader)
    for row in reader:
        if len(row) < 6:
            continue
        pname = row[1].lower()
        if pname not in ('control.exe', 'worker.exe'):
            continue
        op = row[3]
        path = row[4].lower()
        # Исключаем системный control.exe (Панель управления Windows)
        if 'system32\\control.exe' in path:
            continue
        is_relevant_img = (op == 'Load Image') and any(k in path for k in ('lab6_8', 'libzmq', 'libsodium', 'ws2_32'))
        is_relevant_file = (op == 'CreateFile') and any(k in path for k in ('lab6_8\\worker.exe', 'lab6_8\\control.exe', 'libzmq.dll', 'libsodium'))
        if op in keep_ops or is_relevant_img or is_relevant_file:
            rows.append(row)
            seen_procs.add(pname)
with open(r'$csv', 'w', encoding='utf-8-sig', newline='') as f:
    w = csv.writer(f)
    w.writerow(header)
    w.writerows(rows)
print(f'Сохранено {len(rows)} событий в procmon.CSV (процессы: {sorted(seen_procs)})')
if 'control.exe' not in seen_procs or 'worker.exe' not in seen_procs:
    raise SystemExit('ОШИБКА: в procmon.CSV не попали оба процесса control.exe и worker.exe!')
"

Write-Host "5. Обновление отчёта report\report.docx..."
python "$PSScriptRoot\report\generate_report.py"

Write-Host "6. Удаление временных файлов (procmon.PML и report\generate_report.py)..."
Remove-Item -Force -ErrorAction SilentlyContinue $pml
Remove-Item -Force -ErrorAction SilentlyContinue "$PSScriptRoot\report\generate_report.py"

Write-Host "Готово! Отчёт report\report.docx обновлён и проверен."
