#pragma once

#include <fcntl.h>
#include <sys/socket.h>

namespace fake
{
inline int shutdownSocket = -1;
}

inline int lwip_fcntl(int socket, int command, int flags)
{
    return socket == 17 && command == F_SETFL && flags == 0 ? 0 : -1;
}

inline int lwip_shutdown(int socket, int how)
{
    if (how != SHUT_RDWR)
        return -1;
    fake::shutdownSocket = socket;
    return 0;
}
