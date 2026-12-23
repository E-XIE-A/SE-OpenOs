#include "openos.h"
int main(const char *arg, uint64_t leftovers) {
    (void)leftovers;
    struct proc_info info;
    if (sys_info(&info)) return 1;
    print("Hello from a protected program. pid ");
    print_number(info.pid);
    if (*arg) { print(", argument: "); print(arg); }
    print("\nUsing ");
    print_number(info.pages * USER_PAGE / 1024);
    print(" KiB of ");
    print_number(info.limit_pages * USER_PAGE / 1024);
    print(" KiB allowed.\n");
    return 0;
}
