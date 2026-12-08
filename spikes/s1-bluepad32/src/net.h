#pragma once
// WiFi station that reconnects forever (never logs secrets) + tiny HTTP server for measurements.
int net_start(const char* ssid, const char* password);
