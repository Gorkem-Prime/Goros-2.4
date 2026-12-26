#include "kernel.h"

/* GOROS biçimlendirilmiş çıktı */

typedef struct
{
    char* buffer;
    size_t size;
    size_t written;
} printf_writer_t;

static void writer_putc(printf_writer_t* writer, char c)
{
    if (writer->buffer != NULL && writer->written + 1 < writer->size)
        writer->buffer[writer->written] = c;

    writer->written++;
}

static void writer_puts(printf_writer_t* writer, const char* str)
{
    if (str == NULL)
        str = "(null)";

    while (*str != '\0')
        writer_putc(writer, *str++);
}

static void writer_pad(printf_writer_t* writer, char c, int count)
{
    for (int i = 0; i < count; i++)
        writer_putc(writer, c);
}

static void writer_uint(printf_writer_t* writer, uint64_t value,
                        uint32_t base, int uppercase, int negative,
                        int width, char pad, int prefix)
{
    const char* digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    char temp[64];
    int length = 0;

    if (value == 0)
    {
        temp[length++] = '0';
    }
    else
    {
        while (value > 0 && length < (int)sizeof(temp))
        {
            temp[length++] = digits[value % base];
            value /= base;
        }
    }

    int total = length + (negative ? 1 : 0) + prefix;

    if (pad == '0')
    {
        if (negative)
            writer_putc(writer, '-');
        else if (prefix >= 2)
            writer_puts(writer, "0x");

        writer_pad(writer, '0', width - total);
    }
    else
    {
        writer_pad(writer, ' ', width - total);

        if (negative)
            writer_putc(writer, '-');
        else if (prefix >= 2)
            writer_puts(writer, "0x");
    }

    while (length > 0)
        writer_putc(writer, temp[--length]);
}

static void format_into(printf_writer_t* writer, const char* format, va_list args)
{
    for (const char* p = format; *p != '\0'; p++)
    {
        if (*p != '%')
        {
            writer_putc(writer, *p);
            continue;
        }

        p++;

        if (*p == '\0')
            break;

        char pad = ' ';
        int width = 0;

        if (*p == '0')
        {
            pad = '0';
            p++;
        }

        while (*p >= '0' && *p <= '9')
        {
            width = width * 10 + (*p - '0');
            p++;
        }

        int long_count = 0;

        while (*p == 'l')
        {
            long_count++;
            p++;
        }

        switch (*p)
        {
        case '%':
            writer_putc(writer, '%');
            break;

        case 'c':
        {
            char c = (char)va_arg(args, int);
            writer_pad(writer, ' ', width - 1);
            writer_putc(writer, c);
            break;
        }

        case 's':
        {
            const char* s = va_arg(args, const char*);

            if (s == NULL)
                s = "(null)";

            int length = (int)strlen(s);
            writer_pad(writer, ' ', width - length);
            writer_puts(writer, s);
            break;
        }

        case 'd':
        case 'i':
        {
            int64_t value = (long_count >= 2) ? va_arg(args, int64_t)
                                              : (int64_t)va_arg(args, int);
            int negative = value < 0;
            uint64_t magnitude = negative ? (uint64_t)(-value) : (uint64_t)value;

            writer_uint(writer, magnitude, 10, 0, negative, width, pad, 0);
            break;
        }

        case 'u':
        {
            uint64_t value = (long_count >= 2) ? va_arg(args, uint64_t)
                                               : (uint64_t)va_arg(args, unsigned int);

            writer_uint(writer, value, 10, 0, 0, width, pad, 0);
            break;
        }

        case 'x':
        case 'X':
        {
            uint64_t value = (long_count >= 2) ? va_arg(args, uint64_t)
                                               : (uint64_t)va_arg(args, unsigned int);

            writer_uint(writer, value, 16, (*p == 'X'), 0, width, pad, 0);
            break;
        }

        case 'p':
        {
            uint64_t value = (uint64_t)(uintptr_t)va_arg(args, void*);

            writer_puts(writer, "0x");
            writer_uint(writer, value, 16, 0, 0, width > 0 ? width - 2 : 16, '0', 0);
            break;
        }

        default:
            writer_putc(writer, '%');
            writer_putc(writer, *p);
            break;
        }
    }
}

int vsnprintf(char* buffer, size_t size, const char* format, va_list args)
{
    printf_writer_t writer;

    writer.buffer = buffer;
    writer.size = size;
    writer.written = 0;

    if (format == NULL)
        format = "";

    format_into(&writer, format, args);

    if (buffer != NULL && size > 0)
    {
        size_t end = writer.written < size ? writer.written : size - 1;
        buffer[end] = '\0';
    }

    return (int)writer.written;
}

int snprintf(char* buffer, size_t size, const char* format, ...)
{
    va_list args;
    va_start(args, format);

    int result = vsnprintf(buffer, size, format, args);

    va_end(args);
    return result;
}

void kvprintf(const char* format, va_list args)
{
    char buffer[512];

    vsnprintf(buffer, sizeof(buffer), format, args);

    for (size_t i = 0; buffer[i] != '\0'; i++)
    {
        graphics_console_putc(buffer[i]);
        serial_putc(buffer[i]);
    }
}

void kprintf(const char* format, ...)
{
    va_list args;
    va_start(args, format);

    kvprintf(format, args);

    va_end(args);
}
