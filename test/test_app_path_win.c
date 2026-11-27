#include "test_app_path.h"
#include <stdlib.h>

int test_set_app_path(const char *app_path)
{
    return _putenv_s("SQLI_IPC_APP_PATH", app_path != NULL ? app_path : "");
}
