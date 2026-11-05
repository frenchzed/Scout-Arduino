// httpd_query_key_value() from ESP-IDF 5.5 components/esp_http_server/src/httpd_parse.c, unchanged, so the tests
// parse queries and form bodies exactly like the Scout.
// SPDX-FileCopyrightText: 2018-2025 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
esp_err_t httpd_query_key_value(const char *qry_str, const char *key, char *val, size_t val_size)
{
    if (qry_str == NULL || key == NULL || val == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    const char *qry_ptr = qry_str;

    while (strlen(qry_ptr)) {
        /* Search for the '=' character. Else, it would mean
         * that the parameter is invalid */
        const char *val_ptr = strchr(qry_ptr, '=');
        if (!val_ptr) {
            break;
        }
        size_t offset = val_ptr - qry_ptr;

        /* If the key, does not match, continue searching.
         * Compare lengths first as key from url is not
         * null terminated (has '=' in the end) */
        if ((offset != strlen(key)) ||
            (strncasecmp(qry_ptr, key, offset))) {
            /* Get the name=val string. Multiple name=value pairs
             * are separated by '&' */
            qry_ptr = strchr(val_ptr, '&');
            if (!qry_ptr) {
                break;
            }
            qry_ptr++;
            continue;
        }

        /* Locate start of next query */
        qry_ptr = strchr(++val_ptr, '&');
        /* Or this could be the last query, in which
         * case get to the end of query string */
        if (!qry_ptr) {
            qry_ptr = val_ptr + strlen(val_ptr);
        }

        /* Query value length does not include terminating null */
        size_t val_len = qry_ptr - val_ptr;

        /* Copy value to the caller's buffer. */
        size_t copy_len = MIN(val_len, val_size - 1);
        /* If buffer length is smaller than needed, return truncation error */
        if (copy_len < val_len) {
            return ESP_ERR_HTTPD_RESULT_TRUNC;
        }
        memcpy(val, val_ptr, copy_len);
        val[copy_len] = '\0';

        return ESP_OK;
    }
    
    return ESP_ERR_NOT_FOUND;
}
