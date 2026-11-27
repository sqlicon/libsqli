#define _POSIX_C_SOURCE 200809L
#include "test_app_path.h"
#include <stdlib.h>

int test_set_app_path(const char *app_path)
{
    return app_path != NULL ? setenv("SQLI_IPC_APP_PATH", app_path, 1) :
                              unsetenv("SQLI_IPC_APP_PATH");
}
