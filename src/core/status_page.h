// GET /status: read-only HTML overview (no token; nothing secret on it). malloc'd, NULL on OOM.
#pragma once
#include "core/app.h"

char* status_page_html(const app_t* app);
