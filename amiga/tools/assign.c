/* A tiny Assign for the test machine, which boots without Workbench's C: commands.
 *   assign NAME: PATH      (creates PATH if it is missing)
 *   assign NAME: PATH ADD  (adds PATH to an existing assign) */
#include <exec/types.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>

#include <string.h>

int main(int argc, char **argv)
{
    char name[64];
    BPTR lock;
    size_t n;
    if (argc < 3) {
        Printf((STRPTR) "usage: assign NAME: PATH [ADD]\n");
        return 10;
    }
    n = strlen(argv[1]);
    if (n == 0 || n >= sizeof name || argv[1][n - 1] != ':') return 10;
    memcpy(name, argv[1], n - 1);
    name[n - 1] = 0;
    lock = Lock((STRPTR)argv[2], SHARED_LOCK);
    if (!lock) {
        lock = CreateDir((STRPTR)argv[2]);
        if (lock) { UnLock(lock); lock = Lock((STRPTR)argv[2], SHARED_LOCK); }
    }
    if (!lock) {
        Printf((STRPTR) "assign: can't find %s\n", (LONG)argv[2]);
        return 20;
    }
    if (argc > 3 && !strcmp(argv[3], "ADD")) {
        if (!AssignAdd((STRPTR)name, lock)) { UnLock(lock); return 20; }
    } else if (!AssignLock((STRPTR)name, lock)) {
        UnLock(lock);
        return 20;
    }
    return 0;
}
