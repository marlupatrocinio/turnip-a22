#include <errno.h>
struct hw_module_t;
int hw_get_module(const char *id, const struct hw_module_t **module)
{
    (void)id;
    *module = 0;
    return -ENOENT;
}
