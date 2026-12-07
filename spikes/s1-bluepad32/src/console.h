#pragma once
// Extra serial-console commands (registered into Bluepad32's esp_console REPL on UART0):
//   screen  -> "SCREEN 64 32 <len> <base64 RGB888>"   (pixel-exact framebuffer, no WiFi needed)
//   health  -> "HEALTH <json>"
// Call after uni_init() (which starts the REPL).
void console_register(void);
