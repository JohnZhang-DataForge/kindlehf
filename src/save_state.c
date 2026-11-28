#define _FILE_OFFSET_BITS 64
#include "save_state.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAVE_HEADER_SIZE 32u
#define SAVE_MAX_PAYLOAD (64u * 1024u * 1024u)

static const uint8_t save_magic[8] = { 'K','H','F','S','T','A','T','E' };

static void set_error(char *error, size_t size, const char *message) {
    if (error && size) snprintf(error, size, "%s", message);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t size) {
    size_t i;
    crc = ~crc;
    for (i = 0; i < size; i++) {
        unsigned bit;
        crc ^= data[i];
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static void put_u32le(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static uint32_t get_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int ensure_parent_directory(const char *path) {
    char parent[1024];
    char *slash;
    char *p;
    size_t length;

    if (!path || strlen(path) >= sizeof(parent)) return -1;
    strcpy(parent, path);
    slash = strrchr(parent, '/');
    if (!slash) return 0;
    if (slash == parent) return 0;
    *slash = '\0';
    for (p = parent + 1; ; p++) {
        if (*p == '/' || *p == '\0') {
            char saved = *p;
            *p = '\0';
            if (mkdir(parent, 0755) != 0 && errno != EEXIST) return -1;
            *p = saved;
            if (!saved) break;
        }
    }
    length = strlen(parent);
    return length ? 0 : -1;
}

static int write_all(int fd, const void *buffer, size_t size) {
    const uint8_t *p = (const uint8_t *)buffer;
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n > 0) { p += n; size -= (size_t)n; }
        else if (n < 0 && errno == EINTR) continue;
        else return -1;
    }
    return 0;
}

static int read_all(int fd, void *buffer, size_t size) {
    uint8_t *p = (uint8_t *)buffer;
    while (size) {
        ssize_t n = read(fd, p, size);
        if (n > 0) { p += n; size -= (size_t)n; }
        else if (n < 0 && errno == EINTR) continue;
        else return -1;
    }
    return 0;
}

int save_state_build_path(const char *rom_path, uint32_t rom_crc,
                          unsigned slot, char *out, size_t out_size) {
    const char *base, *dot;
    char safe[49];
    size_t i, n = 0;
    int written;

    if (!rom_path || !*rom_path || !out || !out_size ||
        slot < 1u || slot > KINDLEHF_SAVE_SLOT_COUNT) return -1;

    base = strrchr(rom_path, '/');
    base = base ? base + 1 : rom_path;
    dot = strrchr(base, '.');
    for (i = 0; base[i] && n < sizeof(safe) - 1; i++) {
        if (dot && base + i >= dot) break;
        safe[n++] = (char)(isalnum((unsigned char)base[i]) ||
                           base[i] == '-' || base[i] == '_' ? base[i] : '_');
    }
    if (!n) { memcpy(safe, "game", 4); n = 4; }
    safe[n] = '\0';

    written = snprintf(out, out_size, KINDLEHF_SAVE_STATE_DIR "/%s-%08x-slot%u.khs",
                       safe, rom_crc, slot);
    return written > 0 && (size_t)written < out_size ? 0 : -1;
}

int save_state_crc32_file(const char *path, uint32_t *crc_out) {
    FILE *file;
    uint8_t buffer[16384];
    size_t n;
    uint32_t crc = 0;

    if (!path || !crc_out) return -1;
    file = fopen(path, "rb");
    if (!file) return -1;
    while ((n = fread(buffer, 1, sizeof(buffer), file)) > 0)
        crc = crc32_update(crc, buffer, n);
    if (ferror(file)) { fclose(file); return -1; }
    if (fclose(file) != 0) return -1;
    *crc_out = crc;
    return 0;
}

int save_state_write_file(const char *path, uint32_t system, unsigned slot,
                          uint32_t rom_crc, const void *payload,
                          size_t payload_size, char *error, size_t error_size) {
    uint8_t header[SAVE_HEADER_SIZE] = {0};
    char temp_path[1024];
    int fd = -1, result = -1;
    int n;

    if (!path || !*path || !payload || !payload_size ||
        payload_size > SAVE_MAX_PAYLOAD || slot < 1u ||
        slot > KINDLEHF_SAVE_SLOT_COUNT) {
        set_error(error, error_size, "Invalid save-state data.");
        return -1;
    }
    if (ensure_parent_directory(path) != 0) {
        set_error(error, error_size, "Cannot create the save-state directory.");
        return -1;
    }

    memcpy(header, save_magic, sizeof(save_magic));
    put_u32le(header + 8, 1u);
    put_u32le(header + 12, system);
    put_u32le(header + 16, slot);
    put_u32le(header + 20, rom_crc);
    put_u32le(header + 24, (uint32_t)payload_size);
    put_u32le(header + 28, crc32_update(0, (const uint8_t *)payload, payload_size));

    n = snprintf(temp_path, sizeof(temp_path), "%s.tmp.%ld", path, (long)getpid());
    if (n <= 0 || (size_t)n >= sizeof(temp_path)) {
        set_error(error, error_size, "Save-state path is too long.");
        return -1;
    }
    fd = open(temp_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        set_error(error, error_size, "Cannot open the temporary save-state file.");
        return -1;
    }
    if (write_all(fd, header, sizeof(header)) != 0 ||
        write_all(fd, payload, payload_size) != 0 || fsync(fd) != 0) {
        set_error(error, error_size, "Could not write the complete save-state file.");
        goto done;
    }
    if (close(fd) != 0) { fd = -1; set_error(error, error_size, "Could not close the save-state file."); goto done; }
    fd = -1;
    if (rename(temp_path, path) != 0) {
        set_error(error, error_size, "Could not commit the save-state file.");
        goto done;
    }
    result = 0;
    if (error && error_size) error[0] = '\0';

done:
    if (fd >= 0) close(fd);
    if (result != 0) unlink(temp_path);
    return result;
}

int save_state_read_file(const char *path, uint32_t system, unsigned slot,
                         uint32_t rom_crc, size_t expected_size,
                         uint8_t **payload_out, size_t *payload_size_out,
                         char *error, size_t error_size) {
    uint8_t header[SAVE_HEADER_SIZE], *payload = NULL, extra;
    uint32_t payload_size, payload_crc;
    struct stat st;
    int fd = -1, result = -1;

    if (payload_out) *payload_out = NULL;
    if (payload_size_out) *payload_size_out = 0;
    if (!path || !payload_out || !payload_size_out ||
        slot < 1u || slot > KINDLEHF_SAVE_SLOT_COUNT) {
        set_error(error, error_size, "Invalid save-state request.");
        return -1;
    }
    fd = open(path, O_RDONLY);
    if (fd < 0) { set_error(error, error_size, "No save state exists in this slot."); return -1; }
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)SAVE_HEADER_SIZE ||
        read_all(fd, header, sizeof(header)) != 0) {
        set_error(error, error_size, "Save-state file is incomplete or unreadable.");
        goto done;
    }
    if (memcmp(header, save_magic, sizeof(save_magic)) != 0 ||
        get_u32le(header + 8) != 1u) {
        set_error(error, error_size, "Unsupported or invalid save-state format.");
        goto done;
    }
    if (get_u32le(header + 12) != system || get_u32le(header + 16) != slot ||
        get_u32le(header + 20) != rom_crc) {
        set_error(error, error_size, "This save state belongs to a different game or slot.");
        goto done;
    }
    payload_size = get_u32le(header + 24);
    payload_crc = get_u32le(header + 28);
    if (!payload_size || payload_size > SAVE_MAX_PAYLOAD ||
        (expected_size && payload_size != expected_size) ||
        st.st_size != (off_t)(SAVE_HEADER_SIZE + payload_size)) {
        set_error(error, error_size, "Save-state size does not match this emulator core.");
        goto done;
    }
    payload = (uint8_t *)malloc(payload_size);
    if (!payload) { set_error(error, error_size, "Not enough memory to load this save state."); goto done; }
    if (read_all(fd, payload, payload_size) != 0 ||
        read(fd, &extra, 1) != 0 ||
        crc32_update(0, payload, payload_size) != payload_crc) {
        set_error(error, error_size, "Save-state data is truncated or corrupted.");
        goto done;
    }
    *payload_out = payload;
    *payload_size_out = payload_size;
    payload = NULL;
    if (error && error_size) error[0] = '\0';
    result = 0;

done:
    free(payload);
    if (fd >= 0) close(fd);
    return result;
}
