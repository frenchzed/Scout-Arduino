#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>
typedef int esp_err_t;
#define ESP_OK 0
#define MIN(a,b) ((a)<(b)?(a):(b))
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_HTTPD_RESULT_TRUNC 0xb004
typedef void* httpd_handle_t;
typedef enum { HTTPD_400_BAD_REQUEST, HTTPD_401_UNAUTHORIZED, HTTPD_403_FORBIDDEN } httpd_err_code_t;
#define HTTPD_RESP_USE_STRLEN -1
#define HTTPD_SOCK_ERR_TIMEOUT -3
typedef enum { HTTP_GET, HTTP_POST } httpd_method_t;
typedef void (*httpd_free_ctx_fn_t)(void *ctx);
typedef struct { const char *uri; size_t content_len; std::string reqbody; size_t recvpos; int timeouts; std::string query, status, type, body; int code;
  int method; httpd_handle_t handle; void *sess_ctx; httpd_free_ctx_fn_t free_ctx; int wstype; std::string wsdata; } httpd_req_t;
typedef struct { const char *uri; httpd_method_t method; esp_err_t (*handler)(httpd_req_t*); void *user_ctx; } httpd_uri_t;
size_t httpd_req_get_url_query_len(httpd_req_t*);
esp_err_t httpd_req_get_url_query_str(httpd_req_t*, char*, size_t);
esp_err_t httpd_query_key_value(const char*, const char*, char*, size_t);
esp_err_t httpd_resp_send_err(httpd_req_t*, httpd_err_code_t, const char*);
esp_err_t httpd_resp_send_500(httpd_req_t*); esp_err_t httpd_resp_send_404(httpd_req_t*);
esp_err_t httpd_resp_send(httpd_req_t*, const char*, ssize_t);
esp_err_t httpd_resp_send_chunk(httpd_req_t*, const char*, ssize_t);
esp_err_t httpd_resp_set_hdr(httpd_req_t*, const char*, const char*);
esp_err_t httpd_resp_set_type(httpd_req_t*, const char*);
esp_err_t httpd_resp_set_status(httpd_req_t*, const char*);
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t*, const char*, char*, size_t);
int httpd_req_recv(httpd_req_t*, char*, size_t);
// WebSocket: a request carries one received frame (wstype, wsdata)
typedef enum { HTTPD_WS_TYPE_CONTINUE = 0x0, HTTPD_WS_TYPE_TEXT = 0x1, HTTPD_WS_TYPE_BINARY = 0x2 } httpd_ws_type_t;
typedef struct { bool final; bool fragmented; httpd_ws_type_t type; uint8_t *payload; size_t len; } httpd_ws_frame_t;
esp_err_t httpd_ws_recv_frame(httpd_req_t*, httpd_ws_frame_t*, size_t);
