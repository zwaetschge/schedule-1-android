/* Host Linux Unity 2022.3.62f2 PlayerMain harness.
 * Loads official UnityPlayer.so next to our statically lifted GameAssembly.so
 * so we can trace real Unity engine <-> lifted GameAssembly.dll execution live.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

typedef int (*PlayerMainFn)(int argc, char **argv);

int main(int argc, char **argv) {
    void *up = dlopen("./UnityPlayer.so", RTLD_NOW | RTLD_GLOBAL);
    if (!up) {
        fprintf(stderr, "[s1_unity_host] dlopen(./UnityPlayer.so) failed: %s\n", dlerror());
        return 2;
    }
    PlayerMainFn pm = (PlayerMainFn)dlsym(up, "_Z10PlayerMainiPPc");
    if (!pm) {
        fprintf(stderr, "[s1_unity_host] dlsym(_Z10PlayerMainiPPc) failed: %s\n", dlerror());
        return 3;
    }
    fprintf(stderr, "[s1_unity_host] Invoking official Unity 2022.3.62f2 PlayerMain...\n");
    int rc = pm(argc, argv);
    fprintf(stderr, "[s1_unity_host] PlayerMain exited rc=%d\n", rc);
    return rc;
}
