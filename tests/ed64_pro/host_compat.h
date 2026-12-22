/* Writable disk staging is used only by the Pro host tests. */
#ifndef ED64_PRO_HOST_COMPAT_H
#define ED64_PRO_HOST_COMPAT_H
#include <stdbool.h>
#include <fatfs/ff.h>
#ifndef FA_WRITE
#define FA_WRITE 2
#endif
bool flashcart_read_rom_bytes (
    uint32_t base, uint32_t capacity, uint32_t offset, void *data, uint32_t size
) {
    (void)base;
    return data && size > 0 && offset <= capacity && size <= capacity - offset;
}
#endif
