/*
 * This file is part of the Aaru Remote Server.
 * Copyright (c) 2019-2026 Natalia Portillo.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#include <sys/types.h>

// Old systems, such as Mac OS X 10.1, need these before arpa/inet.h and net/if.h
#include <sys/socket.h>
#include <netinet/in.h>

#include <arpa/inet.h>
#ifdef AARUREMOTE_NO_IFADDRS_H
#include <net/if.h>
#include <sys/ioctl.h>
#else
#include <ifaddrs.h>
#endif
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/time.h>
#include <unistd.h>

#include "../aaruremote.h"
#include "unix.h"

#ifdef AARUREMOTE_NO_IFADDRS_H
// Without getifaddrs(), as on Mac OS X before 10.2, the interfaces' addresses are asked to a socket. The BSD records
// are as long as their addresses.
int PrintNetworkAddresses()
{
    struct ifconf  ifc;
    struct ifreq  *ifr;
    char          *buf;
    char          *ptr;
    size_t         addr_len;
    int            fd;

    fd = socket(AF_INET, SOCK_DGRAM, 0);

    if(fd < 0) return -1;

    buf = malloc(8192);

    if(!buf)
    {
        close(fd);
        return -1;
    }

    ifc.ifc_len = 8192;
    ifc.ifc_buf = buf;

    if(ioctl(fd, SIOCGIFCONF, &ifc) < 0)
    {
        free(buf);
        close(fd);
        return -1;
    }

    printf("Available addresses:\n");

    for(ptr = buf; ptr < buf + ifc.ifc_len; ptr += sizeof(ifr->ifr_name) + addr_len)
    {
        ifr      = (struct ifreq *)ptr;
        addr_len = ifr->ifr_addr.sa_len > sizeof(struct sockaddr) ? ifr->ifr_addr.sa_len : sizeof(struct sockaddr);

        if(ifr->ifr_addr.sa_family == AF_INET)
            printf("%s port %d\n", inet_ntoa(((struct sockaddr_in *)&ifr->ifr_addr)->sin_addr), AARUREMOTE_PORT);
    }

    free(buf);
    close(fd);

    return 0;
}
#else
int PrintNetworkAddresses()
{
    int             ret;
    struct ifaddrs *ifa;
    struct ifaddrs *ifa_start;
    char            ipv4_address[INET_ADDRSTRLEN];

    ret = getifaddrs(&ifa);

    if(ret) return -1;

    ifa_start = ifa;

    printf("Available addresses:\n");
    while(ifa != NULL)
    {
        if(ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET)
        {
            inet_ntop(AF_INET, &((struct sockaddr_in *)ifa->ifa_addr)->sin_addr, ipv4_address, INET_ADDRSTRLEN);
            printf("%s port %d\n", ipv4_address, AARUREMOTE_PORT);
        }

        ifa = ifa->ifa_next;
    }

    freeifaddrs(ifa_start);

    return 0;
}
#endif

char *PrintIpv4Address(struct in_addr addr) { return inet_ntoa(addr); }

void *NetSocket(uint32_t domain, uint32_t type, uint32_t protocol)
{
    NetworkContext *ctx;

    ctx = malloc(sizeof(NetworkContext));

    if(!ctx) return NULL;

    ctx->fd = socket(domain, type, protocol);

    if(ctx->fd < 0)
    {
        free(ctx);
        return NULL;
    }

    return ctx;
}

int32_t NetBind(void *net_ctx, struct sockaddr *addr, socklen_t addrlen)
{
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    return bind(ctx->fd, addr, addrlen);
}

int32_t NetListen(void *net_ctx, uint32_t backlog)
{
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    return listen(ctx->fd, backlog);
}

void *NetAccept(void *net_ctx, struct sockaddr *addr, socklen_t *addrlen)
{
    NetworkContext *ctx = net_ctx;
    NetworkContext *cli_ctx;

    if(!ctx) return NULL;

    cli_ctx = malloc(sizeof(NetworkContext));

    if(!cli_ctx) return NULL;

    cli_ctx->fd = accept(ctx->fd, addr, addrlen);

    if(cli_ctx->fd < 0)
    {
        free(cli_ctx);
        return NULL;
    }

    return cli_ctx;
}

int32_t NetRecv(void *net_ctx, void *buf, int32_t len, uint32_t flags)
{
    NetworkContext *ctx = net_ctx;
    int32_t         got_once;
    int32_t         got_total = 0;

    if(!ctx) return -1;

    while(len > 0)
    {
        got_once = recv(ctx->fd, buf, len, flags);

        if(got_once < 0 && got_total == 0) return -1;

        if(got_once <= 0) break;

        buf += got_once;
        got_total += got_once;
        len -= got_once;
    }

    return got_total;
}

int32_t NetWrite(void *net_ctx, const void *buf, int32_t size)
{
    NetworkContext *ctx     = net_ctx;
    const char     *charbuf = buf;
    int32_t         sent_once;
    int32_t         sent_total = 0;

    if(!ctx) return -1;

    while(size > 0)
    {
        sent_once = write(ctx->fd, charbuf, size);

        if(sent_once < 0 && sent_total == 0) return -1;

        if(sent_once <= 0) break;

        charbuf += sent_once;
        sent_total += sent_once;
        size -= sent_once;
    }

    return sent_total;
}

int32_t NetPoll(void *net_ctx, uint32_t timeout_ms)
{
    fd_set          readfds;
    struct timeval  timeout;
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    FD_ZERO(&readfds);
    FD_SET(ctx->fd, &readfds);

    timeout.tv_sec  = timeout_ms / 1000;
    timeout.tv_usec = (timeout_ms % 1000) * 1000;

    return select(ctx->fd + 1, &readfds, NULL, NULL, &timeout);
}

int32_t NetClose(void *net_ctx)
{
    int             ret;
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    ret = close(ctx->fd);
    free(ctx);
    return ret;
}
