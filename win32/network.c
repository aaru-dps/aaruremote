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

#include <winsock2.h>
#include <windows.h>

#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "win32.h"
#include "../aaruremote.h"

typedef ULONG(WINAPI *GetAdaptersAddressesFn)(ULONG, ULONG, PVOID, PIP_ADAPTER_ADDRESSES, PULONG);
typedef DWORD(WINAPI *GetAdaptersInfoFn)(PIP_ADAPTER_INFO, PULONG);

/* Windows XP and later */
static int PrintAdaptersAddresses(GetAdaptersAddressesFn get_adapters_addresses)
{
    ULONG                       ret;
    ULONG                       family     = AF_INET;
    ULONG                       flags      = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    PIP_ADAPTER_ADDRESSES       pAddresses = NULL;
    PIP_ADAPTER_ADDRESSES       pCurrAddresses = NULL;
    PIP_ADAPTER_UNICAST_ADDRESS pUnicast       = NULL;
    ULONG                       outBufLen      = 32768;

    pAddresses = (IP_ADAPTER_ADDRESSES *)HeapAlloc(GetProcessHeap(), 0, outBufLen);

    if(pAddresses == NULL)
    {
        printf("Memory allocation failed for IP_ADAPTER_ADDRESSES struct\n");
        return -1;
    }

    ret = get_adapters_addresses(family, flags, NULL, pAddresses, &outBufLen);

    if(ret != NO_ERROR)
    {
        HeapFree(GetProcessHeap(), 0, pAddresses);

        return ret;
    }

    pCurrAddresses = pAddresses;

    printf("Available addresses:\n");

    while(pCurrAddresses)
    {
        pUnicast = pCurrAddresses->FirstUnicastAddress;

        while(pUnicast != NULL)
        {
            printf("%s port %d\n", inet_ntoa(((struct sockaddr_in *)pUnicast->Address.lpSockaddr)->sin_addr),
                   AARUREMOTE_PORT);
            pUnicast = pUnicast->Next;
        }

        pCurrAddresses = pCurrAddresses->Next;
    }

    HeapFree(GetProcessHeap(), 0, pAddresses);

    return 0;
}

/* Windows 98 and 2000, which have no GetAdaptersAddresses */
static int PrintAdaptersInfo(GetAdaptersInfoFn get_adapters_info)
{
    DWORD            ret;
    PIP_ADAPTER_INFO pAdapters = NULL;
    PIP_ADAPTER_INFO pAdapter;
    PIP_ADDR_STRING  pAddress;
    ULONG            outBufLen = 32768;

    pAdapters = (IP_ADAPTER_INFO *)HeapAlloc(GetProcessHeap(), 0, outBufLen);

    if(pAdapters == NULL)
    {
        printf("Memory allocation failed for IP_ADAPTER_INFO struct\n");
        return -1;
    }

    ret = get_adapters_info(pAdapters, &outBufLen);

    if(ret != NO_ERROR)
    {
        HeapFree(GetProcessHeap(), 0, pAdapters);

        return ret;
    }

    printf("Available addresses:\n");

    for(pAdapter = pAdapters; pAdapter != NULL; pAdapter = pAdapter->Next)
        for(pAddress = &pAdapter->IpAddressList; pAddress != NULL; pAddress = pAddress->Next)
            if(strcmp(pAddress->IpAddress.String, "0.0.0.0") != 0)
                printf("%s port %d\n", pAddress->IpAddress.String, AARUREMOTE_PORT);

    HeapFree(GetProcessHeap(), 0, pAdapters);

    return 0;
}

/* Without the IP Helper, as on Windows 95 and NT 4.0: the addresses of the host's own name */
static int PrintHostAddresses()
{
    WSADATA         ws;
    char            name[256];
    struct hostent *host;
    struct in_addr  addr;
    int             i;

    if(WSAStartup(MAKEWORD(2, 0), &ws)) return -1;

    if(gethostname(name, sizeof(name)) != 0 || (host = gethostbyname(name)) == NULL)
    {
        WSACleanup();
        return -1;
    }

    printf("Available addresses:\n");

    for(i = 0; host->h_addr_list[i] != NULL; i++)
    {
        memcpy(&addr, host->h_addr_list[i], sizeof(addr));
        printf("%s port %d\n", inet_ntoa(addr), AARUREMOTE_PORT);
    }

    WSACleanup();

    return 0;
}

int PrintNetworkAddresses()
{
    HMODULE                iphlpapi;
    GetAdaptersAddressesFn get_adapters_addresses;
    GetAdaptersInfoFn      get_adapters_info;
    int                    ret;

    /* Looked up at run time, as GetAdaptersAddresses is not in Windows 2000 nor the IP Helper in Windows NT 4.0 */
    iphlpapi = LoadLibraryA("iphlpapi.dll");

    if(!iphlpapi) return PrintHostAddresses();

    get_adapters_addresses = (GetAdaptersAddressesFn)GetProcAddress(iphlpapi, "GetAdaptersAddresses");
    get_adapters_info      = (GetAdaptersInfoFn)GetProcAddress(iphlpapi, "GetAdaptersInfo");

    if(get_adapters_addresses)
        ret = PrintAdaptersAddresses(get_adapters_addresses);
    else if(get_adapters_info)
        ret = PrintAdaptersInfo(get_adapters_info);
    else
        ret = PrintHostAddresses();

    FreeLibrary(iphlpapi);

    return ret;
}

char *PrintIpv4Address(struct in_addr addr) { return inet_ntoa(addr); }

void *NetSocket(uint32_t domain, uint32_t type, uint32_t protocol)
{
    WSADATA         ws;
    int             ret;
    NetworkContext *ctx;

    ret = WSAStartup(MAKEWORD(2, 0), &ws);

    if(ret)
    {
        printf("Error %d initializing WinSocks.", WSAGetLastError());
        return NULL;
    }

    ctx = malloc(sizeof(NetworkContext));

    if(!ctx) return NULL;

    ctx->socket = socket(domain, type, protocol);

    if(ctx->socket == INVALID_SOCKET)
    {
        printf("Error %d creating socket", WSAGetLastError());
        free(ctx);
        return NULL;
    }

    return ctx;
}

int32_t NetBind(void *net_ctx, struct sockaddr *addr, socklen_t addrlen)
{
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    return bind(ctx->socket, addr, addrlen);
}

int32_t NetListen(void *net_ctx, uint32_t backlog)
{
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    return listen(ctx->socket, backlog);
}

void *NetAccept(void *net_ctx, struct sockaddr *addr, socklen_t *addrlen)
{
    NetworkContext *ctx = net_ctx;
    NetworkContext *cli_ctx;

    if(!ctx) return NULL;

    cli_ctx = malloc(sizeof(NetworkContext));

    if(!cli_ctx) return NULL;

    cli_ctx->socket = accept(ctx->socket, addr, addrlen);

    if(cli_ctx->socket == INVALID_SOCKET)
    {
        free(cli_ctx);
        return NULL;
    }

    return cli_ctx;
}

int32_t NetRecv(void *net_ctx, void *buf, int32_t len, uint32_t flags)
{
    NetworkContext *ctx     = net_ctx;
    char           *charbuf = buf;
    int32_t         got_once;
    int32_t         got_total = 0;

    if(!ctx) return -1;

    while(len > 0)
    {
        got_once = recv(ctx->socket, charbuf, len, flags);

        if(got_once < 0 && got_total == 0) return -1;

        if(got_once <= 0) break;

        charbuf += got_once;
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
        sent_once = send(ctx->socket, charbuf, size, 0);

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
    FD_SET(ctx->socket, &readfds);

    timeout.tv_sec  = timeout_ms / 1000;
    timeout.tv_usec = (timeout_ms % 1000) * 1000;

    return select(0, &readfds, NULL, NULL, &timeout);
}

int32_t NetClose(void *net_ctx)
{
    int             ret;
    NetworkContext *ctx = net_ctx;

    if(!ctx) return -1;

    ret = closesocket(ctx->socket);
    free(ctx);
    return ret;
}
