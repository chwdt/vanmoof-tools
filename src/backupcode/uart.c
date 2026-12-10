#include "uart.h"

void
uart_putc(char c)
{
	/* Bounded TXE wait: on the live bootloader UART this spins only a few
	 * thousand cycles per byte; if the UART were somehow disabled it gives
	 * up instead of hanging the halt. */
	uint32_t guard = 0x100000u;

	while (!(USART1_SR & USART_SR_TXE) && guard)
		guard--;
	USART1_DR = (uint8_t)c;
}

void
uart_puts(const char *s)
{
	while (*s)
		uart_putc(*s++);
}

void
uart_put_u16(uint16_t v)
{
	char buf[6];
	int  n = 0;

	do {
		buf[n++] = (char)('0' + (v % 10u));
		v /= 10u;
	} while (v);
	while (n)
		uart_putc(buf[--n]);
}

void
uart_flush(void)
{
	uint32_t guard = 0x400000u;

	while (!(USART1_SR & USART_SR_TC) && guard)
		guard--;
}
