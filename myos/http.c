#include "kernel.h"

#define HTTP_RESPONSE_MAX 8192
#define HTTP_REQUEST_MAX 256

static int http_length(const char* s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

int http_get(const uint8_t ip[4], const char* path,
             char* output, int capacity,
             int* out_length, int* status_code) {
    int fd;
    int request_length;
    int sent = 0;
    int received = 0;
    int result;
    int header_end = -1;
    int status = 0;
    char request[HTTP_REQUEST_MAX];

    if (!ip || !path || !output || capacity < 128 ||
        !out_length || !status_code || path[0] != '/') {
        return -1;
    }

    *out_length = 0;
    *status_code = 0;
    output[0] = 0;

    fd = sock_open_tcp();
    if (fd < 0) return -2;

    result = sock_connect(fd, ip, 80);
    if (result <= 0) return -3;

    request[0] = 0;

    str_concat(request, "GET ");
    str_concat(request, path);
    str_concat(request, " HTTP/1.1\r\nHost: ");

    {
        char number[4];
        for (int i = 0; i < 4; i++) {
            int value = ip[i];
            int digits = 0;

            if (value >= 100) {
                number[digits++] = (char)('0' + value / 100);
                value %= 100;
            }
            if (digits || value >= 10) {
                number[digits++] = (char)('0' + value / 10);
                value %= 10;
            }
            number[digits++] = (char)('0' + value);
            number[digits] = 0;

            str_concat(request, number);
            if (i != 3) str_concat(request, ".");
        }
    }

    str_concat(request, "\r\nUser-Agent: Smiggles/1.0\r\n");
    str_concat(request, "Accept: */*\r\n");
    str_concat(request, "Connection: close\r\n\r\n");

    request_length = http_length(request);

    while (sent < request_length) {
        result = sock_send(fd, (const uint8_t*)request + sent,
                           request_length - sent);
        if (result <= 0) {
            sock_close(fd);
            return -4;
        }
        sent += result;
    }

    while (received < capacity - 1) {
        int count = 0;
        result = sock_recv(fd, (uint8_t*)output + received,capacity - 1 - received, &count);

        if (result > 0 && count > 0) {
            received += count;
            continue;
        }

        if (result == -3) break;
        if (result == 0) {
            if (received > 0) break;
            continue;
        }

        if (result <= -2) {
            sock_close(fd);
            return -5;
        }
    }

    sock_close(fd);
    output[received] = 0;

    /* Find the end of the HTTP response headers. */
    for (int i = 0; i + 3 < received; i++) {
        if (output[i] == '\r' && output[i + 1] == '\n' &&
            output[i + 2] == '\r' && output[i + 3] == '\n') {
            header_end = i + 4;
            break;
        }
    }

    if (header_end < 0) return -6;

    /* Read the three-digit HTTP status code. */
    for (int i = 0; i + 3 < header_end; i++) {
        if (output[i] == ' ' &&
            output[i + 1] >= '0' && output[i + 1] <= '9' &&
            output[i + 2] >= '0' && output[i + 2] <= '9' &&
            output[i + 3] >= '0' && output[i + 3] <= '9') {
            status = (output[i + 1] - '0') * 100 +
                     (output[i + 2] - '0') * 10 +
                     (output[i + 3] - '0');
            break;
        }
    }

    /* Move the response body over the headers. */
    {
        int body_length = received - header_end;

        for (int i = 0; i < body_length; i++)
            output[i] = output[header_end + i];

        output[body_length] = 0;
        *out_length = body_length;
        *status_code = status;
    }

    return 1;
}
