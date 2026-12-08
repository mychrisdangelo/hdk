// USB tether on UART0 (core/tether.h protocol), sharing the line with ESP-IDF logs.
#pragma once
#include <stdint.h>

int tether_uart_start(void);  // installs the UART driver, starts rx/tx tasks, says HELLO
typedef struct {
  uint32_t rx_requests, rx_bad, tx_answers, tx_lines, dropped;
} tether_stats_t;
void tether_uart_stats(tether_stats_t* out);
