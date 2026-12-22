// Stand-in for picotool.exe. The locally built picotool 2.2.0 (WinLibs GCC 15.2) crashes on `coprodis`,
// which only reformats a disassembly listing (.dis) and is not needed for a working firmware. This shim
// copies the listing unchanged for `coprodis` and passes every other command to picotool-real.exe, next
// to it, with the same arguments, returning its exit code.
#include <windows.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "coprodis")) {
        const char *in = NULL, *out = NULL;
        for (int i = 2; i < argc; i++) {
            if (argv[i][0] == '-') continue;                  // --quiet and friends
            if (!in) in = argv[i]; else if (!out) out = argv[i];
        }
        if (in && out) {
            if (!strcmp(in, out)) return 0;                   // in place: leave it as it is
            return CopyFileA(in, out, FALSE) ? 0 : 1;
        }
    }

    char self[MAX_PATH];
    GetModuleFileNameA(NULL, self, MAX_PATH);
    char *slash = strrchr(self, '\\');
    if (slash) slash[1] = '\0';
    char cmd[32768];
    int n = snprintf(cmd, sizeof(cmd), "\"%spicotool-real.exe\"", self);
    for (int i = 1; i < argc && n < (int)sizeof(cmd) - 4; i++)
        n += snprintf(cmd + n, sizeof(cmd) - n, " \"%s\"", argv[i]);

    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "picotool shim: cannot run picotool-real.exe\n");
        return 127;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    return (int)code;
}
