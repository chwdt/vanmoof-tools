#ifndef BACKUPCODE_UART_H
#define BACKUPCODE_UART_H

#include "util.h"

/* USART1 -- muco-boot's console/YModem UART (the only USART its image
 * references). It is already clocked and configured (115200 8N1) when the
 * bootloader hands off to us, so we just push bytes; we never change the baud,
 * so output matches whatever terminal the operator uploaded from. */
#define USART1_SR  (*(volatile uint32_t *)0x40011000u)
#define USART1_DR  (*(volatile uint32_t *)0x40011004u)
#define USART1_CR1 (*(volatile uint32_t *)0x4001100Cu)
#define USART_SR_TXE  (1u << 7)
#define USART_SR_TC   (1u << 6)
#define USART_SR_RXNE (1u << 5)
#define USART_CR1_UE (1u << 13)
#define USART_CR1_TE (1u << 3)
#define USART_CR1_RE (1u << 2)
#define KEY_ESC 0x1B

/* --- status output on muco-boot's console UART ---------------------------- */

void uart_putc(char c);
void uart_puts(const char *s);
void uart_put_u16(uint16_t v);

/* Wait for the last byte to fully leave the shift register (TC) so a reset
 * right after doesn't truncate the message. Bounded: a dead UART can't block. */
void uart_flush(void);

#endif
