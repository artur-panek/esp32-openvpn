#pragma once
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>

int lwip_socket(int domain, int type, int protocol);
int lwip_fcntl(int fd, int command, int value);
int lwip_setsockopt(int fd, int level, int option, const void* value, socklen_t length);
int lwip_bind(int fd, const sockaddr* address, socklen_t length);
int lwip_connect(int fd, const sockaddr* address, socklen_t length);
int lwip_select(int count, fd_set* reads, fd_set* writes, fd_set* errors, timeval* timeout);
int lwip_getsockopt(int fd, int level, int option, void* value, socklen_t* length);
int lwip_send(int fd, const void* buffer, size_t size, int flags);
int lwip_recv(int fd, void* buffer, size_t size, int flags);
int lwip_ioctl(int fd, long command, void* value);
int lwip_close(int fd);
