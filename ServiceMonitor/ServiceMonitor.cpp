#include <windows.h>
#include <tlhelp32.h>
#include <winsvc.h>
#include <iostream>
#include <string>
#include <ctime>
#include <conio.h>

#pragma comment(lib, "advapi32.lib")

std::wstring activeSqlServiceName = L"MSSQL$SQLEXPRESS";
bool autoRestartEnabled = false;
bool wasAppRunning = false;

// Текущее время
std::wstring GetCurrentTimeStr() {
    time_t now = time(nullptr);
    tm localTm;
    localtime_s(&localTm, &now);
    wchar_t buf[32];
    wcsftime(buf, 32, L"[%H:%M:%S]", &localTm);
    return std::wstring(buf);
}

// Путь к WpfApp2.exe
std::wstring GetTargetAppPath() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir(path);
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        dir = dir.substr(0, pos + 1);
    }
    return dir + L"WpfApp2.exe";
}

// 1. Проверка процесса через WinAPI Toolhelp32
bool IsProcessRunning(const std::wstring& processName, DWORD* outPid = nullptr) {
    bool exists = false;
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hSnap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe;
        pe.dwSize = sizeof(PROCESSENTRY32W);
        if (Process32FirstW(hSnap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, processName.c_str()) == 0) {
                    exists = true;
                    if (outPid) *outPid = pe.th32ProcessID;
                    break;
                }
            } while (Process32NextW(hSnap, &pe));
        }
        CloseHandle(hSnap);
    }
    return exists;
}

// 2. Запуск WpfApp2.exe через CreateProcessW
void LaunchTargetApp() {
    if (IsProcessRunning(L"WpfApp2.exe")) {
        std::wcout << GetCurrentTimeStr() << L" WpfApp2.exe уже запущено.\n";
        return;
    }

    std::wstring appPath = GetTargetAppPath();
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};

    if (CreateProcessW(appPath.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        std::wcout << GetCurrentTimeStr() << L" Успешный запуск: " << appPath << L"\n";
    }
    else {
        std::wcout << GetCurrentTimeStr() << L" Ошибка запуска WpfApp2.exe (Код: " << GetLastError()
            << L"). Поместите EXE в одну папку.\n";
    }
}

// 3. Остановка WpfApp2.exe через TerminateProcess
void StopTargetApp() {
    DWORD pid = 0;
    if (!IsProcessRunning(L"WpfApp2.exe", &pid)) {
        std::wcout << GetCurrentTimeStr() << L" WpfApp2.exe не запущено.\n";
        return;
    }

    HANDLE hProc = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (hProc) {
        if (TerminateProcess(hProc, 0)) {
            std::wcout << GetCurrentTimeStr() << L" Процесс WpfApp2.exe (PID: " << pid << L") остановлен.\n";
        }
        CloseHandle(hProc);
    }
    else {
        std::wcout << GetCurrentTimeStr() << L" Ошибка остановки процесса (нет прав).\n";
    }
}

// 4. Проверка состояния службы SQL Server через WinAPI
std::wstring QuerySqlServiceState() {
    SC_HANDLE hSCM = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!hSCM) return L"Нет доступа к SCM";

    const wchar_t* candidates[] = { L"MSSQL$SQLEXPRESS", L"MSSQLSERVER", L"MSSQLLocalDB" };
    std::wstring result = L"Служба не найдена";

    for (const wchar_t* svcName : candidates) {
        SC_HANDLE hSvc = OpenServiceW(hSCM, svcName, SERVICE_QUERY_STATUS);
        if (hSvc) {
            activeSqlServiceName = svcName;
            SERVICE_STATUS status;
            if (QueryServiceStatus(hSvc, &status)) {
                switch (status.dwCurrentState) {
                case SERVICE_RUNNING:       result = L"РАБОТАЕТ (" + activeSqlServiceName + L")"; break;
                case SERVICE_STOPPED:       result = L"ОСТАНОВЛЕНА (" + activeSqlServiceName + L")"; break;
                case SERVICE_START_PENDING: result = L"ЗАПУСКАЕТСЯ..."; break;
                case SERVICE_STOP_PENDING:  result = L"ОСТАНАВЛИВАЕТСЯ..."; break;
                default:                    result = L"ПЕРЕХОДНОЕ СОСТОЯНИЕ"; break;
                }
            }
            CloseServiceHandle(hSvc);
            break;
        }
    }

    CloseServiceHandle(hSCM);
    return result;
}

// 5. Запуск службы SQL Server
void StartSqlService() {
    SC_HANDLE hSCM = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!hSCM) {
        std::wcout << GetCurrentTimeStr() << L" Нет доступа к диспетчеру служб.\n";
        return;
    }

    SC_HANDLE hSvc = OpenServiceW(hSCM, activeSqlServiceName.c_str(), SERVICE_START | SERVICE_QUERY_STATUS);
    if (!hSvc) {
        std::wcout << GetCurrentTimeStr() << L" Не удалось открыть службу " << activeSqlServiceName
            << L" (запустите от имени Администратора).\n";
        CloseServiceHandle(hSCM);
        return;
    }

    if (StartServiceW(hSvc, 0, nullptr)) {
        std::wcout << GetCurrentTimeStr() << L" Служба " << activeSqlServiceName << L" запускается...\n";
    }
    else {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_ALREADY_RUNNING) {
            std::wcout << GetCurrentTimeStr() << L" Служба " << activeSqlServiceName << L" уже работает.\n";
        }
        else {
            std::wcout << GetCurrentTimeStr() << L" Ошибка запуска службы (Код: " << err << L").\n";
        }
    }

    CloseServiceHandle(hSvc);
    CloseServiceHandle(hSCM);
}

// Отрисовка текущего статуса в консоли
void PrintDashboard(bool isAppRunning, const std::wstring& sqlStatus) {
    system("cls");
    std::wcout << L"====================================================\n";
    std::wcout << L"          SERVICE MONITOR (C++ WinAPI Console)      \n";
    std::wcout << L"====================================================\n";
    std::wcout << L" Время проверки : " << GetCurrentTimeStr() << L"\n";
    std::wcout << L" WpfApp2.exe    : " << (isAppRunning ? L"АКТИВНО" : L"ОСТАНОВЛЕНО") << L"\n";
    std::wcout << L" SQL Server     : " << sqlStatus << L"\n";
    std::wcout << L" Автоперезапуск : " << (autoRestartEnabled ? L"ВКЛЮЧЕН" : L"ВЫКЛЮЧЕН") << L"\n";
    std::wcout << L"====================================================\n";
    std::wcout << L" Управление клавишами:\n";
    std::wcout << L" [1] Запустить WpfApp2.exe\n";
    std::wcout << L" [2] Остановить WpfApp2.exe\n";
    std::wcout << L" [3] Запустить службу SQL Server\n";
    std::wcout << L" [4] Вкл/Выкл автоперезапуск WpfApp2.exe\n";
    std::wcout << L" [0] Выход\n";
    std::wcout << L"====================================================\n";
}

int main() {
    // Настройка кодировки консоли для корректного вывода кириллицы
    SetConsoleOutputCP(1251);
    SetConsoleCP(1251);
    setlocale(LC_ALL, "Russian");

    wasAppRunning = IsProcessRunning(L"WpfApp2.exe");

    while (true) {
        bool isRunning = IsProcessRunning(L"WpfApp2.exe");
        std::wstring sqlStatus = QuerySqlServiceState();

        PrintDashboard(isRunning, sqlStatus);

        if (!isRunning && wasAppRunning) {
            std::wcout << GetCurrentTimeStr() << L" ВНИМАНИЕ: WpfApp2.exe завершило работу!\n";
            if (autoRestartEnabled) {
                std::wcout << GetCurrentTimeStr() << L" Выполняется автоперезапуск...\n";
                LaunchTargetApp();
                isRunning = IsProcessRunning(L"WpfApp2.exe");
            }
        }
        wasAppRunning = isRunning;

        // Ожидаем 2 секунды, проверяя нажатия клавиш без блокировки
        for (int i = 0; i < 20; ++i) {
            if (_kbhit()) {
                int key = _getch();
                if (key == '1') {
                    LaunchTargetApp();
                    Sleep(1000);
                    break;
                }
                else if (key == '2') {
                    StopTargetApp();
                    Sleep(1000);
                    break;
                }
                else if (key == '3') {
                    StartSqlService();
                    Sleep(1000);
                    break;
                }
                else if (key == '4') {
                    autoRestartEnabled = !autoRestartEnabled;
                    break;
                }
                else if (key == '0') {
                    return 0;
                }
            }
            Sleep(100);
        }
    }
}