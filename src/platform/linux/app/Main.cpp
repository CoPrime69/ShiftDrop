// The Linux app's entry point (App.h).
#include "platform/linux/app/App.h"

#include <fcntl.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    // The three standard files are there, whatever started us: else the next file opened would be one of them,
    // and what is written to them (GLib's warnings) would go into it.
    int fd = open("/dev/null", O_RDWR | O_CLOEXEC);
    for (; fd >= 0 && fd <= 2; fd = open("/dev/null", O_RDWR | O_CLOEXEC))
        fcntl(fd, F_SETFD, 0);   // one of them now, and theirs to keep
    if (fd > 2)
        close(fd);
    return sd::linuxapp::RunApp(argc, argv);
}
