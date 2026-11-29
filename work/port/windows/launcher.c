/* Jogar.exe: starts the game without a console window.
 *
 * Jogar.bat does the same job, but a .bat always opens a console: it takes the focus off the game
 * and, on a handheld, Windows then raises the touch keyboard over it. This is a GUI-subsystem
 * program (no console of its own) that does what play.bat does: goes to its own folder, sets the same
 * environment, starts MyGameRecomp.exe on the extracted game with a hidden console, its stdout and
 * stderr in logs\last.log, and appends "<date> <time> exit=<code>" to logs\exitcodes.txt when it ends.
 *
 *   Jogar.exe [--env-file <file>] [arguments for MyGameRecomp.exe...]
 *
 * --env-file: a text file of NAME=VALUE lines set before the start (what the test rig's test.env is).
 * Variables already in the environment are overwritten by the fixed ones below, like in play.bat; the
 * env file is applied after them.
 *
 * Build (scripts/build-windows.sh):
 *   x86_64-w64-mingw32-gcc -O2 -s -static -mwindows -municode launcher.c -o Jogar.exe
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define GAME_EXE L"MyGameRecomp.exe"
#define EBOOT L"disc\\PS3_GAME\\USRDIR\\EBOOT.elf"

static void fail(const wchar_t* msg)
{
    MessageBoxW(NULL, msg, L"inFAMOUS 2", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

static int file_exists(const wchar_t* p)
{
    const DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* NAME=VALUE lines (UTF-8 or ASCII, CRLF or LF); blank lines and ';' / '#' lines are skipped. */
static void apply_env_file(const wchar_t* path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    const DWORD cap = 64 * 1024;
    char* buf = (char*)malloc(cap + 1);
    DWORD n = 0;
    if (buf && ReadFile(h, buf, cap, &n, NULL)) {
        buf[n] = 0;
        char* p = buf;
        if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
        while (*p) {
            char* e = p;
            while (*e && *e != '\n') e++;
            char* next = *e ? e + 1 : e;
            while (e > p && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
            *e = 0;
            char* eq = strchr(p, '=');
            if (*p && *p != ';' && *p != '#' && eq && eq != p) {
                *eq = 0;
                wchar_t name[256], val[2048];
                if (MultiByteToWideChar(CP_UTF8, 0, p, -1, name, 256) && MultiByteToWideChar(CP_UTF8, 0, eq + 1, -1, val, 2048))
                    SetEnvironmentVariableW(name, val);
            }
            p = next;
        }
    }
    free(buf);
    CloseHandle(h);
}

static void append_exit(DWORD code)
{
    HANDLE h = CreateFileW(L"logs\\exitcodes.txt", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char line[96];
    const int len = snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u exit=%ld\r\n", t.wYear, t.wMonth, t.wDay, t.wHour,
                             t.wMinute, t.wSecond, (long)code);
    DWORD w;
    if (len > 0) WriteFile(h, line, (DWORD)len, &w, NULL);
    CloseHandle(h);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    (void)inst; (void)prev; (void)cmdline; (void)show;

    wchar_t dir[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) { fail(L"Nao consegui achar a pasta do jogo."); return 1; }
    wchar_t* s = wcsrchr(dir, L'\\');
    if (s) *s = 0;
    SetCurrentDirectoryW(dir);

    if (!file_exists(EBOOT)) {
        fail(L"disc\\PS3_GAME\\USRDIR\\EBOOT.elf nao encontrado ao lado deste arquivo.\n\n"
             L"Coloque o Jogar.exe, o MyGameRecomp.exe e as DLLs na pasta que tem disc\\ e dev_flash\\.");
        return 1;
    }
    if (!file_exists(GAME_EXE)) { fail(L"MyGameRecomp.exe nao encontrado ao lado deste arquivo."); return 1; }

    SetEnvironmentVariableW(L"PS3RECOMP_VK_WINDOW", L"1");
    SetEnvironmentVariableW(L"PS3RECOMP_VK_GUEST_PROGRAMS", L"1");
    SetEnvironmentVariableW(L"PS3RECOMP_ENG_FPSLOG", L"1");
    SetEnvironmentVariableW(L"PS3_VERBOSE", L"0");

    /* The arguments after our own: --env-file is ours, the rest goes to the game. */
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) { fail(L"Linha de comando invalida."); return 1; }
    size_t cap = 4096;
    for (int i = 1; i < argc; i++) cap += wcslen(argv[i]) * 2 + 4;
    wchar_t* cl = (wchar_t*)malloc(cap * sizeof(wchar_t));
    if (!cl) return 1;
    wcscpy(cl, L"\"" GAME_EXE L"\" \"" EBOOT L"\"");
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--env-file") && i + 1 < argc) { apply_env_file(argv[++i]); continue; }
        wcscat(cl, L" \"");
        for (const wchar_t* c = argv[i]; *c; c++) {
            if (*c == L'"') wcscat(cl, L"\\");   /* a quote inside an argument */
            wcsncat(cl, c, 1);
        }
        wcscat(cl, L"\"");
    }
    LocalFree(argv);

    CreateDirectoryW(L"logs", NULL);
    if (!GetEnvironmentVariableW(L"PS3_CRASH_DIR", NULL, 0)) SetEnvironmentVariableW(L"PS3_CRASH_DIR", L"logs");

    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE log = CreateFileW(L"logs\\last.log", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    if (log == INVALID_HANDLE_VALUE) { fail(L"Nao consegui criar logs\\last.log (pasta sem permissao de escrita?)."); return 1; }

    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = log;
    si.hStdError = log;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    if (!CreateProcessW(GAME_EXE, cl, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        wchar_t m[160];
        swprintf(m, 160, L"Nao consegui iniciar o MyGameRecomp.exe (erro %lu).", (unsigned long)GetLastError());
        fail(m);
        return 1;
    }
    free(cl);
    CloseHandle(log);
    CloseHandle(nul);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    append_exit(code);
    return (int)code;
}
