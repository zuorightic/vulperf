#include <stddef.h>
#include <stdint.h>

void *
memcpy(void *destination, const void *source, size_t count)
{
    uint8_t       *dst = (uint8_t *)destination;
    const uint8_t *src = (const uint8_t *)source;
    while (count-- != 0U)
        *dst++ = *src++;
    return destination;
}

void *
memmove(void *destination, const void *source, size_t count)
{
    uint8_t       *dst = (uint8_t *)destination;
    const uint8_t *src = (const uint8_t *)source;
    if (dst < src)
    {
        while (count-- != 0U)
            *dst++ = *src++;
    }
    else
    {
        dst += count;
        src += count;
        while (count-- != 0U)
            *--dst = *--src;
    }
    return destination;
}

void *
memset(void *destination, int value, size_t count)
{
    uint8_t *dst = (uint8_t *)destination;
    while (count-- != 0U)
        *dst++ = (uint8_t)value;
    return destination;
}

