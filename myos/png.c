#include "kernel.h"
#include "filesystem_new.h"
#include "include/memory.h"
#include "include/png.h"
#include <stdint.h>

#define PNG_MAX_FILE_SIZE (8u * 1024u * 1024u)
#define PNG_MAX_PIXELS 3000000u
#define PNG_MAX_DECODED_SIZE (16u * 1024u * 1024u)
#define PNG_HUFFMAN_NODES 640
#define PNG_MAX_ROW_BYTES (4096u * 4u)

typedef struct {
    int16_t child[2];
    int16_t symbol;
} PngHuffmanNode;

typedef struct {
    PngHuffmanNode nodes[PNG_HUFFMAN_NODES];
    int count;
} PngHuffman;

typedef struct {
    const uint8_t* data;
    uint32_t length;
    uint32_t position;
    uint32_t bit_buffer;
    int bit_count;
} PngBitReader;

typedef struct {
    void* data;
    unsigned int order;
    int page_allocation;
} PngAllocation;

typedef struct {
    uint8_t rows[2][PNG_MAX_ROW_BYTES + 1u];
    uint8_t* current_row;
    uint8_t* previous_row;
    uint8_t palette[768];
    uint8_t palette_alpha[256];
    uint32_t width;
    uint32_t height;
    uint32_t row_bytes;
    uint32_t row_stride;
    uint32_t row_offset;
    uint32_t row_index;
    uint32_t palette_length;
    uint32_t alpha_length;
    uint16_t transparent_gray;
    uint16_t transparent_red;
    uint16_t transparent_green;
    uint16_t transparent_blue;
    int color_type;
    int channels;
    int has_transparency;
    int failed;
    uint32_t* pixels;
} PngDecodeContext;

static PngHuffman png_lit_tree;
static PngHuffman png_dist_tree;
static PngHuffman png_code_tree;
static PngDecodeContext png_decode_context;
static uint8_t png_inflate_history[32768];

static uint32_t png_read_be32(const uint8_t* data) {
    return ((uint32_t)data[0] << 24) |
           ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) |
           (uint32_t)data[3];
}

static PngAllocation png_allocate(uint32_t size) {
    PngAllocation allocation = {0, 0, 0};
    if (size == 0) return allocation;
    if (size <= 4096u) {
        allocation.data = kmalloc(size);
        return allocation;
    }

    uint32_t pages = (size + 4095u) / 4096u;
    while ((1u << allocation.order) < pages)
        allocation.order++;
    allocation.data = alloc_pages(allocation.order);
    allocation.page_allocation = allocation.data != 0;
    return allocation;
}

static void png_free(PngAllocation allocation) {
    if (!allocation.data) return;
    if (allocation.page_allocation)
        free_pages(allocation.data, allocation.order);
    else
        kfree(allocation.data);
}

static int png_read_bits(PngBitReader* reader, int count, uint32_t* value) {
    while (reader->bit_count < count) {
        if (reader->position >= reader->length) return 0;
        reader->bit_buffer |=
            (uint32_t)reader->data[reader->position++] << reader->bit_count;
        reader->bit_count += 8;
    }
    *value = reader->bit_buffer & ((1u << count) - 1u);
    reader->bit_buffer >>= count;
    reader->bit_count -= count;
    return 1;
}

static int png_huffman_build(PngHuffman* tree, const uint8_t* lengths,
                             int symbol_count) {
    uint16_t counts[16] = {0};
    uint16_t next_code[16] = {0};
    uint32_t code = 0;
    tree->count = 1;
    tree->nodes[0].child[0] = -1;
    tree->nodes[0].child[1] = -1;
    tree->nodes[0].symbol = -1;

    for (int i = 0; i < symbol_count; i++) {
        if (lengths[i] > 15) return 0;
        if (lengths[i]) counts[lengths[i]]++;
    }
    for (int bits = 1; bits <= 15; bits++) {
        code = (code + counts[bits - 1]) << 1;
        if (code + counts[bits] > (1u << bits)) return 0;
        next_code[bits] = (uint16_t)code;
    }

    for (int symbol = 0; symbol < symbol_count; symbol++) {
        int length = lengths[symbol];
        if (length == 0) continue;
        uint32_t canonical = next_code[length]++;
        uint32_t reversed = 0;
        for (int bit = 0; bit < length; bit++)
            reversed = (reversed << 1) | ((canonical >> bit) & 1u);

        int node = 0;
        for (int bit = 0; bit < length; bit++) {
            if (tree->nodes[node].symbol >= 0) return 0;
            int branch = (reversed >> bit) & 1u;
            int child = tree->nodes[node].child[branch];
            if (child < 0) {
                if (tree->count >= PNG_HUFFMAN_NODES) return 0;
                child = tree->count++;
                tree->nodes[child].child[0] = -1;
                tree->nodes[child].child[1] = -1;
                tree->nodes[child].symbol = -1;
                tree->nodes[node].child[branch] = (int16_t)child;
            }
            node = child;
        }
        if (tree->nodes[node].symbol >= 0 ||
            tree->nodes[node].child[0] >= 0 ||
            tree->nodes[node].child[1] >= 0) return 0;
        tree->nodes[node].symbol = (int16_t)symbol;
    }
    return 1;
}

static int png_huffman_symbol(PngBitReader* reader,
                              const PngHuffman* tree, int* symbol) {
    int node = 0;
    while (node >= 0 && node < tree->count) {
        if (tree->nodes[node].symbol >= 0) {
            *symbol = tree->nodes[node].symbol;
            return 1;
        }
        uint32_t bit;
        if (!png_read_bits(reader, 1, &bit)) return 0;
        node = tree->nodes[node].child[bit];
    }
    return 0;
}

static int png_fixed_trees(void) {
    uint8_t literal_lengths[288];
    uint8_t distance_lengths[32];
    for (int i = 0; i <= 143; i++) literal_lengths[i] = 8;
    for (int i = 144; i <= 255; i++) literal_lengths[i] = 9;
    for (int i = 256; i <= 279; i++) literal_lengths[i] = 7;
    for (int i = 280; i <= 287; i++) literal_lengths[i] = 8;
    for (int i = 0; i < 32; i++) distance_lengths[i] = 5;
    return png_huffman_build(&png_lit_tree, literal_lengths, 288) &&
           png_huffman_build(&png_dist_tree, distance_lengths, 32);
}

static int png_dynamic_trees(PngBitReader* reader) {
    static const uint8_t code_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    uint8_t code_lengths[19] = {0};
    uint8_t lengths[320];
    uint32_t value;
    if (!png_read_bits(reader, 5, &value)) return 0;
    int literal_count = (int)value + 257;
    if (!png_read_bits(reader, 5, &value)) return 0;
    int distance_count = (int)value + 1;
    if (!png_read_bits(reader, 4, &value)) return 0;
    int code_count = (int)value + 4;

    for (int i = 0; i < code_count; i++) {
        if (!png_read_bits(reader, 3, &value)) return 0;
        code_lengths[code_order[i]] = (uint8_t)value;
    }
    if (!png_huffman_build(&png_code_tree, code_lengths, 19)) return 0;

    int total = literal_count + distance_count;
    int used = 0;
    while (used < total) {
        int symbol;
        if (!png_huffman_symbol(reader, &png_code_tree, &symbol)) return 0;
        if (symbol <= 15) {
            lengths[used++] = (uint8_t)symbol;
        } else if (symbol == 16) {
            if (used == 0 || !png_read_bits(reader, 2, &value)) return 0;
            int repeat = (int)value + 3;
            if (repeat > total - used) return 0;
            uint8_t previous = lengths[used - 1];
            while (repeat--) lengths[used++] = previous;
        } else if (symbol == 17 || symbol == 18) {
            int extra = symbol == 17 ? 3 : 7;
            int base = symbol == 17 ? 3 : 11;
            if (!png_read_bits(reader, extra, &value)) return 0;
            int repeat = (int)value + base;
            if (repeat > total - used) return 0;
            while (repeat--) lengths[used++] = 0;
        } else {
            return 0;
        }
    }

    if (lengths[256] == 0) return 0;
    return png_huffman_build(&png_lit_tree, lengths, literal_count) &&
           png_huffman_build(&png_dist_tree, lengths + literal_count,
                             distance_count);
}

static void png_decode_byte(PngDecodeContext* context, uint8_t value);

static int png_inflate_emit(PngDecodeContext* context, uint32_t* written,
                            uint32_t output_length, uint8_t value) {
    if (*written >= output_length) return 0;
    png_inflate_history[*written & 32767u] = value;
    png_decode_byte(context, value);
    (*written)++;
    return 1;
}

static int png_inflate(const uint8_t* input, uint32_t input_length,
                       uint32_t output_length,
                       PngDecodeContext* context) {
    static const uint16_t length_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t length_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
        4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t distance_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
        6145, 8193, 12289, 16385, 24577
    };
    static const uint8_t distance_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8,
        8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    PngBitReader reader = {input, input_length, 0, 0, 0};
    uint32_t written = 0;
    uint32_t final_block = 0;

    while (!final_block) {
        uint32_t block_type;
        if (!png_read_bits(&reader, 1, &final_block) ||
            !png_read_bits(&reader, 2, &block_type)) return 0;
        if (block_type == 0) {
            reader.bit_buffer = 0;
            reader.bit_count = 0;
            uint32_t len;
            uint32_t inverse;
            if (!png_read_bits(&reader, 16, &len) ||
                !png_read_bits(&reader, 16, &inverse) ||
                (len ^ 0xFFFFu) != inverse ||
                len > output_length - written) return 0;
            for (uint32_t i = 0; i < len; i++) {
                uint32_t byte;
                if (!png_read_bits(&reader, 8, &byte) ||
                    !png_inflate_emit(context, &written, output_length,
                                      (uint8_t)byte)) return 0;
            }
            continue;
        }
        if (block_type == 3) return 0;
        if ((block_type == 1 && !png_fixed_trees()) ||
            (block_type == 2 && !png_dynamic_trees(&reader))) return 0;

        for (;;) {
            int symbol;
            if (!png_huffman_symbol(&reader, &png_lit_tree, &symbol))
                return 0;
            if (symbol < 256) {
                if (!png_inflate_emit(context, &written, output_length,
                                      (uint8_t)symbol)) return 0;
            } else if (symbol == 256) {
                break;
            } else {
                if (symbol < 257 || symbol > 285) return 0;
                int length_index = symbol - 257;
                uint32_t extra = 0;
                if (length_extra[length_index] &&
                    !png_read_bits(&reader, length_extra[length_index],
                                   &extra)) return 0;
                uint32_t length = length_base[length_index] + extra;
                if (!png_huffman_symbol(&reader, &png_dist_tree, &symbol) ||
                    symbol < 0 || symbol >= 30) return 0;
                extra = 0;
                if (distance_extra[symbol] &&
                    !png_read_bits(&reader, distance_extra[symbol], &extra))
                    return 0;
                uint32_t distance = distance_base[symbol] + extra;
                if (distance > written || length > output_length - written)
                    return 0;
                for (uint32_t i = 0; i < length; i++) {
                    uint8_t value =
                        png_inflate_history[(written - distance) & 32767u];
                    if (!png_inflate_emit(context, &written, output_length,
                                          value)) return 0;
                }
            }
        }
    }
    return written == output_length && !context->failed &&
           context->row_index == context->height &&
           context->row_offset == 0;
}

static int png_paeth(int left, int above, int upper_left) {
    int estimate = left + above - upper_left;
    int left_distance = estimate - left;
    int above_distance = estimate - above;
    int upper_left_distance = estimate - upper_left;
    if (left_distance < 0) left_distance = -left_distance;
    if (above_distance < 0) above_distance = -above_distance;
    if (upper_left_distance < 0) upper_left_distance = -upper_left_distance;
    if (left_distance <= above_distance &&
        left_distance <= upper_left_distance) return left;
    if (above_distance <= upper_left_distance) return above;
    return upper_left;
}

static uint32_t png_composite(uint8_t red, uint8_t green, uint8_t blue,
                              uint8_t alpha) {
    uint32_t inverse = 255u - alpha;
    red = (uint8_t)((red * alpha + 255u * inverse + 127u) / 255u);
    green = (uint8_t)((green * alpha + 255u * inverse + 127u) / 255u);
    blue = (uint8_t)((blue * alpha + 255u * inverse + 127u) / 255u);
    return ((uint32_t)red << 16) | ((uint32_t)green << 8) | blue;
}

static void png_decode_row(PngDecodeContext* context) {
    uint8_t* row = context->current_row + 1;
    const uint8_t* previous = context->row_index
        ? context->previous_row + 1 : 0;
    uint8_t filter = context->current_row[0];
    if (filter > 4) {
        context->failed = 1;
        return;
    }

    for (uint32_t x = 0; x < context->row_bytes; x++) {
        int left = x >= (uint32_t)context->channels
            ? row[x - context->channels] : 0;
        int above = previous ? previous[x] : 0;
        int upper_left = previous && x >= (uint32_t)context->channels
            ? previous[x - context->channels] : 0;
        int predictor = filter == 0 ? 0 : filter == 1 ? left :
                        filter == 2 ? above :
                        filter == 3 ? (left + above) / 2 :
                        png_paeth(left, above, upper_left);
        row[x] = (uint8_t)(row[x] + predictor);
    }

    const uint8_t* source = row;
    for (uint32_t x = 0; x < context->width; x++) {
        uint8_t red, green, blue, alpha = 255;
        if (context->color_type == 0) {
            red = green = blue = source[0];
            if (context->has_transparency &&
                context->transparent_gray == source[0]) alpha = 0;
        } else if (context->color_type == 2) {
            red = source[0];
            green = source[1];
            blue = source[2];
            if (context->has_transparency &&
                context->transparent_red == red &&
                context->transparent_green == green &&
                context->transparent_blue == blue) alpha = 0;
        } else if (context->color_type == 3) {
            uint32_t index = source[0];
            if (index * 3u + 2u >= context->palette_length) {
                context->failed = 1;
                return;
            }
            red = context->palette[index * 3u];
            green = context->palette[index * 3u + 1u];
            blue = context->palette[index * 3u + 2u];
            if (index < context->alpha_length)
                alpha = context->palette_alpha[index];
        } else if (context->color_type == 4) {
            red = green = blue = source[0];
            alpha = source[1];
        } else {
            red = source[0];
            green = source[1];
            blue = source[2];
            alpha = source[3];
        }
        context->pixels[context->row_index * context->width + x] =
            png_composite(red, green, blue, alpha);
        source += context->channels;
    }

    uint8_t* finished_row = context->previous_row;
    context->previous_row = context->current_row;
    context->current_row = finished_row;
    context->row_index++;
    context->row_offset = 0;
}

static void png_decode_byte(PngDecodeContext* context, uint8_t value) {
    if (context->failed) return;
    if (context->row_index >= context->height ||
        context->row_offset >= context->row_stride) {
        context->failed = 1;
        return;
    }
    context->current_row[context->row_offset++] = value;
    if (context->row_offset == context->row_stride)
        png_decode_row(context);
}

void png_release(PngImage* image) {
    if (!image || !image->pixels) return;
    PngAllocation allocation = {image->pixels, 0, 0};
    uint32_t bytes = image->width * image->height * 4u;
    if (bytes > 4096u) {
        uint32_t pages = (bytes + 4095u) / 4096u;
        while ((1u << allocation.order) < pages)
            allocation.order++;
        allocation.page_allocation = 1;
    }
    png_free(allocation);
    image->width = 0;
    image->height = 0;
    image->pixels = 0;
}

int png_load(const char* path, PngImage* image) {
    static const uint8_t signature[8] = {
        137, 80, 78, 71, 13, 10, 26, 10
    };
    if (!path || !image) return 0;
    image->width = 0;
    image->height = 0;
    image->pixels = 0;

    int fd = vfs_open(path, FS_O_READ);
    if (fd < 0) return 0;
    FInode inode;
    if (vfs_fstat(fd, &inode) < 0 || inode.size < 33u ||
        inode.size > PNG_MAX_FILE_SIZE) {
        vfs_close(fd);
        return 0;
    }

    PngAllocation file = png_allocate(inode.size);
    if (!file.data) {
        vfs_close(fd);
        return 0;
    }
    uint32_t file_read = 0;
    while (file_read < inode.size) {
        int chunk = inode.size - file_read > 4096u
            ? 4096 : (int)(inode.size - file_read);
        int result = vfs_read(fd, (char*)file.data + file_read, chunk);
        if (result <= 0 || result > chunk) break;
        file_read += (uint32_t)result;
    }
    int close_result = vfs_close(fd);
    if (file_read != inode.size || close_result != 0) {
        png_free(file);
        return 0;
    }

    uint8_t* bytes = (uint8_t*)file.data;
    for (int i = 0; i < 8; i++) {
        if (bytes[i] != signature[i]) {
            png_free(file);
            return 0;
        }
    }

    uint32_t width = 0, height = 0, idat_size = 0;
    uint8_t bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t palette[768];
    uint8_t palette_alpha[256];
    uint32_t palette_length = 0, alpha_length = 0;
    uint16_t transparent_gray = 0, transparent_red = 0;
    uint16_t transparent_green = 0, transparent_blue = 0;
    int has_transparency = 0, has_header = 0, has_end = 0;
    for (int i = 0; i < 256; i++) palette_alpha[i] = 255;

    uint32_t offset = 8;
    while (offset <= inode.size - 12u) {
        uint32_t length = png_read_be32(bytes + offset);
        if (length > inode.size - offset - 12u) break;
        const uint8_t* type = bytes + offset + 4;
        const uint8_t* data = bytes + offset + 8;
        if (type[0] == 'I' && type[1] == 'H' &&
            type[2] == 'D' && type[3] == 'R') {
            if (has_header || length != 13) break;
            width = png_read_be32(data);
            height = png_read_be32(data + 4);
            bit_depth = data[8];
            color_type = data[9];
            interlace = data[12];
            has_header = 1;
        } else if (type[0] == 'P' && type[1] == 'L' &&
                   type[2] == 'T' && type[3] == 'E') {
            if (length == 0 || length > sizeof(palette) ||
                length % 3u != 0) break;
            for (uint32_t i = 0; i < length; i++) palette[i] = data[i];
            palette_length = length;
        } else if (type[0] == 't' && type[1] == 'R' &&
                   type[2] == 'N' && type[3] == 'S') {
            has_transparency = 1;
            if (color_type == 3) {
                if (length > sizeof(palette_alpha)) break;
                for (uint32_t i = 0; i < length; i++)
                    palette_alpha[i] = data[i];
                alpha_length = length;
            } else if (color_type == 0 && length == 2) {
                transparent_gray = (uint16_t)((data[0] << 8) | data[1]);
            } else if (color_type == 2 && length == 6) {
                transparent_red = (uint16_t)((data[0] << 8) | data[1]);
                transparent_green = (uint16_t)((data[2] << 8) | data[3]);
                transparent_blue = (uint16_t)((data[4] << 8) | data[5]);
            }
        } else if (type[0] == 'I' && type[1] == 'D' &&
                   type[2] == 'A' && type[3] == 'T') {
            if (length > PNG_MAX_FILE_SIZE - idat_size) break;
            idat_size += length;
        } else if (type[0] == 'I' && type[1] == 'E' &&
                   type[2] == 'N' && type[3] == 'D') {
            has_end = 1;
            break;
        } else if ((type[0] & 0x20u) == 0 &&
                   !(type[0] == 'I' && type[1] == 'H' &&
                     type[2] == 'D' && type[3] == 'R')) {
            break;
        }
        offset += length + 12u;
    }

    int channels = color_type == 0 ? 1 : color_type == 2 ? 3 :
                   color_type == 3 ? 1 : color_type == 4 ? 2 :
                   color_type == 6 ? 4 : 0;
    if (!has_header || !has_end || width == 0 || height == 0 ||
        width > 4096u || height > 4096u ||
        width > PNG_MAX_PIXELS / height || channels == 0 ||
        bit_depth != 8 || interlace != 0 || idat_size < 6u ||
        (color_type == 3 && palette_length == 0)) {
        png_free(file);
        return 0;
    }

    uint32_t row_bytes = width * (uint32_t)channels;
    uint32_t raw_size = (row_bytes + 1u) * height;
    uint32_t pixel_bytes = width * height * 4u;
    if (raw_size > PNG_MAX_DECODED_SIZE ||
        pixel_bytes > PNG_MAX_DECODED_SIZE) {
        png_free(file);
        return 0;
    }

    PngAllocation pixels = png_allocate(pixel_bytes);
    if (!pixels.data) {
        png_free(pixels);
        png_free(file);
        return 0;
    }

    uint32_t copied = 0;
    offset = 8;
    while (offset <= inode.size - 12u) {
        uint32_t length = png_read_be32(bytes + offset);
        if (length > inode.size - offset - 12u) break;
        const uint8_t* type = bytes + offset + 4;
        int is_end = type[0] == 'I' && type[1] == 'E' &&
                     type[2] == 'N' && type[3] == 'D';
        if (type[0] == 'I' && type[1] == 'D' &&
            type[2] == 'A' && type[3] == 'T') {
            if (length > idat_size - copied) break;
            for (uint32_t i = 0; i < length; i++)
                bytes[copied++] = bytes[offset + 8 + i];
        }
        offset += length + 12u;
        if (is_end) break;
    }
    if (copied != idat_size) {
        png_free(pixels);
        png_free(file);
        return 0;
    }

    PngDecodeContext* context = &png_decode_context;
    context->width = width;
    context->height = height;
    context->row_bytes = row_bytes;
    context->row_stride = row_bytes + 1u;
    context->row_offset = 0;
    context->row_index = 0;
    context->palette_length = palette_length;
    context->alpha_length = alpha_length;
    context->transparent_gray = transparent_gray;
    context->transparent_red = transparent_red;
    context->transparent_green = transparent_green;
    context->transparent_blue = transparent_blue;
    context->color_type = color_type;
    context->channels = channels;
    context->has_transparency = has_transparency;
    context->failed = 0;
    context->current_row = context->rows[0];
    context->previous_row = context->rows[1];
    context->pixels = (uint32_t*)pixels.data;
    for (uint32_t i = 0; i < palette_length; i++)
        context->palette[i] = palette[i];
    for (uint32_t i = 0; i < alpha_length; i++)
        context->palette_alpha[i] = palette_alpha[i];

    const uint8_t* zlib_data = bytes;
    uint32_t zlib_header = ((uint32_t)zlib_data[0] << 8) | zlib_data[1];
    int inflate_ok =
        (zlib_data[0] & 0x0Fu) == 8 && (zlib_data[0] >> 4) <= 7 &&
        zlib_header % 31u == 0 && (zlib_data[1] & 0x20u) == 0 &&
        png_inflate(zlib_data + 2, idat_size - 6u, raw_size, context);
    png_free(file);
    if (!inflate_ok) {
        png_free(pixels);
        return 0;
    }

    image->width = width;
    image->height = height;
    image->pixels = (uint32_t*)pixels.data;
    return 1;
}
