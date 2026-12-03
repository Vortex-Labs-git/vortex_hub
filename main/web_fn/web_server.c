/**
 * @file web_server.c
 * @brief Hub web UI: one HTTP server, the page at "/" and a WebSocket at "/ws"
 *
 *   phone on hub Wi-Fi  ──http://192.168.4.1/──►  page (index.html, built into the firmware)
 *                       ──ws://192.168.4.1/ws──►  JSON events (web_events.c)
 *
 * Same pattern as the valve / sensor unit:
 *  - The first message on a socket must be "request_hub_info" with the passkey.
 *    Authorization is per socket: a reconnect must send the passkey again.
 *  - Only replies, no broadcast: the page asks "hub_basic_info" every 2 s.
 *
 * View only: the server also answers on the router network (hub's router IP).
 * A browser that is NOT on the hub Wi-Fi subnet gets view_only = true and
 * every "set_..." event is refused here, not only hidden in the page.
 */

#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"

#include "web_fn/web_server.h"
#include "web_fn/web_events.h"


#define WS_MAX_FRAME        2048            // biggest message the page sends (device list)

/*
 * Sockets: broker listener + 15 devices + bridge client (2 ends) + server client
 * + web server (listener, control, WEB_MAX_SOCKETS) + DNS/SNTP  ->  about 30.
 */
#if CONFIG_LWIP_MAX_SOCKETS < 32
#error "Set Component config -> LWIP -> Max number of open sockets (CONFIG_LWIP_MAX_SOCKETS) to 32"
#endif

static const char *TAG = "WEB_SERVER";

static httpd_handle_t s_server = NULL;

/* The page, built in by EMBED_TXTFILES (adds a NUL that is not part of the page) */
extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[]   asm("_binary_index_html_end");



/*===============================================================
 *                  PER-SOCKET AUTHORIZATION
 *==============================================================*/

static int s_auth_fds[WEB_MAX_SOCKETS];

static void auth_reset_all(void)
{
    for (int i = 0; i < WEB_MAX_SOCKETS; i++) s_auth_fds[i] = -1;
}      // a failed / short read can leave half a list

static bool auth_get(int fd)
{
    for (int i = 0; i < WEB_MAX_SOCKETS; i++) {
        if (s_auth_fds[i] == fd) return true;
    }
    return false;
}

static void auth_set(int fd, bool yes)
{
    for (int i = 0; i < WEB_MAX_SOCKETS; i++) {
        if (s_auth_fds[i] == fd) s_auth_fds[i] = -1;          // remove old entry
    }
    if (!yes) return;

    for (int i = 0; i < WEB_MAX_SOCKETS; i++) {
        if (s_auth_fds[i] == -1) { s_auth_fds[i] = fd; return; }
    }
    ESP_LOGW(TAG, "Auth table full, socket %d left unauthorized", fd);
}

/**
 * @brief httpd closes a socket: forget its authorization
 */
static void on_socket_close(httpd_handle_t hd, int sockfd)
{
    auth_set(sockfd, false);
    close(sockfd);                          // overriding close_fn makes closing our job
}



/*===============================================================
 *                  VIEW ONLY (browser not on the hub Wi-Fi)
 *==============================================================*/

/**
 * @brief IPv4 address of the browser (also from an IPv4-mapped IPv6 socket)
 */
static bool peer_ipv4(int fd, uint32_t *addr)
{
    struct sockaddr_storage peer;
    socklen_t len = sizeof(peer);

    if (getpeername(fd, (struct sockaddr *)&peer, &len) != 0) {
        return false;
    }

    if (peer.ss_family == AF_INET) {
        *addr = ((struct sockaddr_in *)&peer)->sin_addr.s_addr;
        return true;
    }
#if CONFIG_LWIP_IPV6
    if (peer.ss_family == AF_INET6) {
        struct sockaddr_in6 *p6 = (struct sockaddr_in6 *)&peer;
        memcpy(addr, &p6->sin6_addr.un.u32_addr[3], 4);       // ::ffff:a.b.c.d
        return true;
    }
#endif
    return false;
}

/**
 * @brief True when the browser is on the hub's own Wi-Fi (full access)
 */
static bool peer_on_hub_wifi(int fd)
{
    esp_netif_t *ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    esp_netif_ip_info_t ip;
    uint32_t peer;

    if (ap == NULL || esp_netif_get_ip_info(ap, &ip) != ESP_OK || !peer_ipv4(fd, &peer)) {
        return false;                                   // unknown -> safe side: view only
    }
    return (peer & ip.netmask.addr) == (ip.ip.addr & ip.netmask.addr);
}



/*===============================================================
 *                  GET /  (the page)
 *==============================================================*/

static esp_err_t page_handler(httpd_req_t *req)
{
    size_t len = (size_t)(index_html_end - index_html_start) - 1;

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");      // page ships in the firmware
    return httpd_resp_send(req, (const char *)index_html_start, len);
}



/*===============================================================
 *                  /ws  (WebSocket)
 *==============================================================*/

/**
 * @brief Send one reply on the same socket
 */
static void ws_reply(httpd_req_t *req, char *json)
{
    httpd_ws_frame_t pkt = {
        .type    = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)json,
        .len     = strlen(json),
    };
    httpd_ws_send_frame(req, &pkt);
}

static esp_err_t ws_handler(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);

    /*----------------- Handshake: new socket, not authorized -----------------*/
    if (req->method == HTTP_GET) {
        auth_set(fd, false);
        return ESP_OK;
    }

    /*----------------- Frame length -----------------*/
    httpd_ws_frame_t pkt = { .type = HTTPD_WS_TYPE_TEXT };
    esp_err_t ret = httpd_ws_recv_frame(req, &pkt, 0);
    if (ret != ESP_OK || pkt.len == 0) {
        return ret;
    }
    if (pkt.len > WS_MAX_FRAME) {
        ESP_LOGW(TAG, "Frame of %d bytes refused", (int)pkt.len);
        return ESP_FAIL;
    }

    /*----------------- Frame data -----------------*/
    uint8_t *buf = calloc(1, pkt.len + 1);
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }
    pkt.payload = buf;

    ret = httpd_ws_recv_frame(req, &pkt, pkt.len);
    if (ret == ESP_OK) {
        bool authorized = auth_get(fd);
        bool view_only  = !peer_on_hub_wifi(fd);

        char *reply = web_events_process((const char *)buf, &authorized, view_only);
        auth_set(fd, authorized);

        if (reply != NULL) {
            ws_reply(req, reply);
            free(reply);
        }
    }

    free(buf);
    return ret;
}



/*===============================================================
 *                  START
 *==============================================================*/

/**
 * @brief Start the web UI (call after wifi_hub_start)
 */
void web_server_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size       = 6144;                 // JSON for up to 15 devices
    config.max_open_sockets = WEB_MAX_SOCKETS;
    config.lru_purge_enable = true;                 // old browser tabs make room for new ones
    config.close_fn         = on_socket_close;

    auth_reset_all();

    if (httpd_start(&s_server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "Web server did not start");
        return;
    }

    httpd_uri_t page = { .uri = "/",   .method = HTTP_GET, .handler = page_handler };
    httpd_uri_t ws   = { .uri = "/ws", .method = HTTP_GET, .handler = ws_handler, .is_websocket = true };

    httpd_register_uri_handler(s_server, &page);
    httpd_register_uri_handler(s_server, &ws);

    ESP_LOGI(TAG, "Web UI on http://192.168.4.1/ (view only from the router network)");
}