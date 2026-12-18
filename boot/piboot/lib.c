/* Minimal freestanding C library for PiBoot. ARMv6 has no divide instruction,
 * so number formatting avoids division. */
#include "piboot.h"

void *memcpy(void *dst, const void *src, size_t n)
{
	uint8_t *d = dst;
	const uint8_t *s = src;
	if ((((uintptr_t)d | (uintptr_t)s | n) & 3) == 0) {
		uint32_t *dw = dst;
		const uint32_t *sw = src;
		for (n >>= 2; n; n--)
			*dw++ = *sw++;
		return dst;
	}
	while (n--)
		*d++ = *s++;
	return dst;
}

void *memset(void *dst, int c, size_t n)
{
	uint8_t *d = dst;
	while (n--)
		*d++ = (uint8_t)c;
	return dst;
}

size_t strlen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

int strcmp(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return (unsigned char)*a - (unsigned char)*b;
}

char *strlcpy_(char *dst, const char *src, size_t n)
{
	size_t i = 0;
	if (n == 0)
		return dst;
	for (; i + 1 < n && src[i]; i++)
		dst[i] = src[i];
	dst[i] = 0;
	return dst;
}

static void puts_(const char *s)
{
	while (*s)
		uart_putc(*s++);
}

static void put_hex(uint32_t v, int width)
{
	static const char digits[] = "0123456789abcdef";
	int started = 0;
	for (int shift = 28; shift >= 0; shift -= 4) {
		unsigned d = (v >> shift) & 0xf;
		if (d || started || shift < width * 4) {
			uart_putc(digits[d]);
			started = 1;
		}
	}
}

static void put_dec(uint32_t v)
{
	static const uint32_t pow10[] = {
		1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
		10000u, 1000u, 100u, 10u, 1u
	};
	int started = 0;
	for (unsigned i = 0; i < sizeof(pow10) / sizeof(pow10[0]); i++) {
		char d = '0';
		while (v >= pow10[i]) {
			v -= pow10[i];
			d++;
		}
		if (d != '0' || started || i == 9) {
			uart_putc(d);
			started = 1;
		}
	}
}

static void vprintf_(const char *fmt, va_list ap)
{
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			if (*fmt == '\n')
				uart_putc('\r');
			uart_putc(*fmt);
			continue;
		}
		int width = 0;
		fmt++;
		while (*fmt == '0')
			fmt++;
		while (*fmt >= '1' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');
		switch (*fmt) {
		case 'x': put_hex(va_arg(ap, uint32_t), width ? width : 1); break;
		case 'p': puts_("0x"); put_hex(va_arg(ap, uint32_t), 8); break;
		case 'u': put_dec(va_arg(ap, uint32_t)); break;
		case 's': puts_(va_arg(ap, const char *)); break;
		case 'c': uart_putc((char)va_arg(ap, int)); break;
		case '%': uart_putc('%'); break;
		default: uart_putc('?'); break;
		}
	}
}

void printf(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vprintf_(fmt, ap);
	va_end(ap);
}

void panic(const char *fmt, ...)
{
	va_list ap;
	puts_("\r\nPiBoot panic: ");
	va_start(ap, fmt);
	vprintf_(fmt, ap);
	va_end(ap);
	puts_("\r\n");
	led_blink_forever(100000, 100000);	/* fast blink: PiBoot panicked */
}
