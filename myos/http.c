#include "kernel.h"

#define HTTP_RESPONSE_MAX 8192
#define HTTP_REQUEST_MAX 256

static int http_length(const char* s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}
static int http_find_header_end(const char* data, int length) {
    for (int i = 0; i + 3 < length; i++) {
        if (data[i] == '\r' && data[i + 1] == '\n' &&
            data[i + 2] == '\r' && data[i + 3] == '\n') {
            return i + 4;
        }
    }
    return -1;
}
static int http_get_location(
    const char* data,
    int length,
    char* output,
    int capacity
) {
    const char key[] = "location:";
    const int key_length = sizeof(key) - 1;

    for (int i = 0; i + key_length <= length; i++) {
        int match = 1;

        for (int j = 0; j < key_length; j++) {
            char c = data[i + j];
            if (c >= 'A' && c <= 'Z') c += 32;

            if (c != key[j]) {
                match = 0;
                break;
            }
        }

        if (!match) continue;

        i += key_length;

        while (i < length &&(data[i] == ' ' || data[i] == '\t'))
            i++;

        int n = 0;

        while (i < length &&data[i] != '\r' &&data[i] != '\n' &&n < capacity - 1)
            output[n++] = data[i++];
        output[n] = 0;
        return n;
    }

    return -1;
}
static int http_get_content_length(const char* data, int length) {
    const char key[] = "Content-Length:";
    const int key_length = sizeof(key) - 1;

    for (int i = 0; i + key_length < length; i++) {
        int match = 1;

        for (int j = 0; j < key_length; j++) {
            char c = data[i + j];

            if (c >= 'A' && c <= 'Z') c += 32;
            if (c != key[j]) {
                match = 0;
                break;
            }
        }

        if (!match) continue;

        i += key_length;

        while (i < length &&(data[i] == ' ' || data[i] == '\t')) i++;

        int value = 0;
        int digits = 0;

        while (i < length && data[i] >= '0' && data[i] <= '9') {
            value = value * 10 + data[i] - '0';
            digits++;
            i++;
        }

        return digits ? value : -1;
    }

    return -1;
}

static int http_is_chunked(const char* data, int length) {
    const char value[] = "transfer-encoding:";
    const int value_length = sizeof(value) - 1;

    for (int i = 0; i + value_length < length; i++) {
        int match = 1;

        for (int j = 0; j < value_length; j++) {
            char c = data[i + j];

            if (c >= 'A' && c <= 'Z') c += 32;
            if (c != value[j]) {
                match = 0;
                break;
            }
        }

        if (!match) continue;

        for (int j = i + value_length; j + 6 <= length; j++) {
            if (data[j] == 'c' || data[j] == 'C') {
                if (j + 7 <= length &&data[j + 1] == 'h' &&data[j + 2] == 'u' &&data[j + 3] == 'n' &&data[j + 4] == 'k' &&data[j + 5] == 'e' &&data[j + 6] == 'd') return 1;
            }
        }
    }

    return 0;
}
static int http_decode_chunked(const char* input, int input_length,char* output, int output_capacity) {
    int in = 0;
    int out = 0;

    while (in < input_length) {
        unsigned int chunk_size = 0;
        int digits = 0;

        while (in < input_length &&input[in] != '\r' && input[in] != ';') {
            char c = input[in++];
            unsigned int digit;

            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else return -31;

            if (chunk_size > (0xFFFFFFFFu - digit) / 16u)
                return -31;

            chunk_size = chunk_size * 16u + digit;
            digits++;
        }

        if (!digits) return -31;

        while (in < input_length && input[in] != '\r')
            in++;

        if (in + 1 >= input_length ||
            input[in] != '\r' || input[in + 1] != '\n')
            return -31;

        in += 2;

        if (chunk_size == 0)
            return out;

        if (chunk_size > (unsigned int)(input_length - in))
            return -20;

        if (out >= output_capacity ||
            chunk_size > (unsigned int)(output_capacity - out - 1))
            return -21;

        for (unsigned int i = 0; i < chunk_size; i++)
            output[out++] = input[in++];

        if (in + 1 >= input_length ||
            input[in] != '\r' || input[in + 1] != '\n')
            return -31;

        in += 2;
    }

    return -31;
}
static int http_chunked_complete(const char* data, int length) {
    int in = 0;

    while (in < length) {
        unsigned int size = 0;
        int digits = 0;

        while (in < length && data[in] != '\r' &&data[in] != ';') {
            char c = data[in++];
            unsigned int digit;

            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else return 0;

            if (size > (0xFFFFFFFFu - digit) / 16u)
                return 0;

            size = size * 16u + digit;
            digits++;
        }

        if (!digits) return 0;

        while (in < length && data[in] != '\r')
            in++;

        if (in + 1 >= length ||
            data[in] != '\r' || data[in + 1] != '\n')
            return 0;

        in += 2;

        if (size == 0)
            return in + 1 < length &&data[in] == '\r' && data[in + 1] == '\n';

        if (size > (unsigned int)(length - in))
            return 0;

        in += (int)size;

        if (in + 1 >= length ||data[in] != '\r' || data[in + 1] != '\n')
            return 0;

        in += 2;
    }

    return 0;
}
int http_get(const uint8_t ip[4], const char* host, const char* path,char* output, int capacity, int* out_length, int* status_code,char* location, int location_capacity) {
    int fd;
    int request_length;
    int sent = 0;
    int received = 0;
    int result;
    int idle_count = 0;
    int header_end = -1;
    int status =0;
    int content_length = -1;
    int chunked = 0;
    char request[HTTP_REQUEST_MAX];

    if (!ip || !host || !host[0] || !path || !output ||capacity < 128 || !out_length || !status_code ||!location || location_capacity < 2 || path[0] != '/')
        return -1;
    *out_length = 0;
    *status_code = 0;
    output[0] = 0;
    location[0] = 0;

    fd = sock_open_tcp();
    if (fd < 0) return -2;

    result = sock_connect(fd, ip, 80);
    if (result <= 0) return -3;

    request[0] = 0;

    str_concat(request, "GET ");
    str_concat(request, path);
    str_concat(request, " HTTP/1.1\r\nHost: ");
    str_concat(request, host);
    str_concat(request, "\r\nUser-Agent: Smiggles/1.0\r\n");
    str_concat(request, "Accept: */*\r\n");
    str_concat(request, "Connection: close\r\n\r\n");

    request_length = http_length(request);

    while (sent < request_length) {
        result = sock_send(fd, (const uint8_t*)request + sent,request_length - sent);
        if (result <= 0) {
            sock_close(fd);
            return -4;
        }
        sent += result;
    }

    while (received < capacity - 1) {
        int count = 0;
        result = sock_recv(fd,(uint8_t*)output + received,capacity - 1 - received,&count);
        if (result > 0 && count > 0) {
            received += count;
            idle_count = 0;
            if (header_end < 0) {
                header_end = http_find_header_end(output, received);
                if (header_end >= 0) {
                    content_length = http_get_content_length(output, header_end);
                    chunked = http_is_chunked(output, header_end);
                }   
            }
            if (header_end >= 0 &&content_length >= 0 &&!chunked &&received >= header_end + content_length) 
                break;
            continue;

        }
        if (result == -3) break;
        if (result == 0){
            if (idle_count>=200) break;
            continue;
        }
        if (result <= -2) {
            sock_close(fd);
            return -5;
        }
    }

    sock_close(fd);
    header_end = http_find_header_end(output, received);
    if (header_end >= 0) {
        content_length = http_get_content_length(output, header_end);
        chunked = http_is_chunked(output, header_end);
    }
    output[received] = 0;
    for (int i = 0; i + 3 < received; i++) {
        if (output[i] == '\r' && output[i + 1] == '\n' &&output[i + 2] == '\r' && output[i + 3] == '\n') {
            header_end = i + 4;
            break;
        }
    }

    if (header_end < 0) return -6;
    {
        int location_length = http_get_location(output, header_end - 2,location, location_capacity);
        if (location_length == -1)
            location[0] = 0;
        else if (location_length <= 0)
            return -8;
    }
    for (int i = 0; i + 3 < header_end; i++) {
        if (output[i] == ' ' &&output[i + 1] >= '0' && output[i + 1] <= '9' &&output[i + 2] >= '0' && output[i + 2] <= '9' &&output[i + 3] >= '0' && output[i + 3] <= '9') {
            status = (output[i + 1] - '0') * 100 +(output[i + 2] - '0') * 10 +(output[i + 3] - '0');
            break;
        }
    }
    {
        int body_length = received - header_end;
        if (chunked) {
            int decoded_length = http_decode_chunked(output + header_end,body_length,output,capacity);
            if (decoded_length < 0)
                return decoded_length;
            body_length = decoded_length;
        } else {
            if (content_length >= 0 && body_length > content_length)
                body_length = content_length;
            for (int i = 0; i < body_length; i++)
                output[i] = output[header_end + i];
        }
        output[body_length] = 0;
        *out_length = body_length;
        *status_code = status;
    }

    return 1;
}
