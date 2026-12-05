#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

using socket_t = SOCKET;
#ifndef INVALID_SOCK
#define INVALID_SOCK INVALID_SOCKET
#endif
#ifndef SOCK_ERR
#define SOCK_ERR SOCKET_ERROR
#endif
#ifndef CLOSE_SOCK
#define CLOSE_SOCK closesocket
#endif
#ifndef SHUTDOWN_WRITE
#define SHUTDOWN_WRITE SD_SEND
#endif
#ifndef SHUTDOWN_BOTH
#define SHUTDOWN_BOTH SD_BOTH
#endif
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <netdb.h>

using socket_t = int;
#ifndef INVALID_SOCK
#define INVALID_SOCK (-1)
#endif
#ifndef SOCK_ERR
#define SOCK_ERR (-1)
#endif
#ifndef CLOSE_SOCK
#define CLOSE_SOCK close
#endif
#ifndef SHUTDOWN_WRITE
#define SHUTDOWN_WRITE SHUT_WR
#endif
#ifndef SHUTDOWN_BOTH
#define SHUTDOWN_BOTH SHUT_RDWR
#endif
#endif
