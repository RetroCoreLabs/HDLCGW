/**************************************************************************
** UPDATE - the HTTPS connection (see update.h)                          **
**                                                                       **
** Chip calls only: the chip library's HTTP client (esp_http_client)     **
** with its list of trusted certificate authorities (esp_crt_bundle).    **
** One file at a time. Not built in the PC tests, which give update.cpp  **
** a scripted stand-in for these three functions.                        **
**                                                                       **
** Ronny Hansen                                                          **
** SPDX-License-Identifier: MIT  Copyright (c) 2026 Ronny Hansen         **
***************************************************************************/
#include "update.h"

#include <string.h>

#include <esp_crt_bundle.h>
#include <esp_http_client.h>

/** How long one network step may take, ms. */
#define HTTP_TIMEOUT_MS 15000

/* The one open file. Used by the update task only. */
static esp_http_client_handle_t g_client = NULL;

int update_http_open(const char *url, int *status, int64_t *length)
{
    esp_http_client_config_t cfg;
    esp_err_t err;
    int64_t len;

    *status = 0;
    *length = -1;
    update_http_close();
    memset(&cfg, 0, sizeof cfg);
    cfg.url = url;
    cfg.timeout_ms = HTTP_TIMEOUT_MS;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;   /* check the server's certificate */
    cfg.user_agent = "HDLCGW";
    g_client = esp_http_client_init(&cfg);
    if (g_client == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    err = esp_http_client_open(g_client, 0);
    if (err != ESP_OK)
    {
        update_http_close();
        return (int)err;
    }
    len = esp_http_client_fetch_headers(g_client);
    if (len < 0)
    {
        update_http_close();
        return ESP_FAIL;
    }
    *status = esp_http_client_get_status_code(g_client);
    /* 0 is what the client gives when the server sent no Content-Length. */
    *length = (len > 0) ? len : -1;
    return 0;
}

int update_http_read(uint8_t *buf, int cap)
{
    if (g_client == NULL)
    {
        return -1;
    }
    return esp_http_client_read(g_client, (char *)buf, cap);
}

void update_http_close(void)
{
    if (g_client != NULL)
    {
        (void)esp_http_client_close(g_client);
        (void)esp_http_client_cleanup(g_client);
        g_client = NULL;
    }
}
