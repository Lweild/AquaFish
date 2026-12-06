// Copy this file to include/secrets.h and fill in your own values.
// include/secrets.h is git-ignored, so real credentials never reach the repo.
#pragma once

#define WIFI_SSID     "your-2.4GHz-hotspot"
#define WIFI_PASSWORD "your-password"

// ---- Node -> gateway link (ESP-NOW) ----
// Not secret, but specific to your gateway board, so it lives here.
// The gateway prints "MAC xx:xx:..." at boot; copy it in this form.
// Leave it commented out and the node broadcasts instead (works, but no delivery ACK).
// #define GATEWAY_MAC {0x24, 0x6F, 0x28, 0x12, 0x34, 0x56}

// ---- Supabase (gateway only) ----
// Project URL, no trailing slash.
#define SUPABASE_URL  "https://your-project-ref.supabase.co"
// Publishable key (sb_publishable_...). Never put the service_role / secret key on a board.
#define SUPABASE_KEY  "sb_publishable_xxxxxxxxxxxxxxxx"
// The gateway's own Supabase Auth user. RLS only lets this user INSERT readings.
#define GATEWAY_EMAIL    "gateway1@aquafish.local"
#define GATEWAY_PASSWORD "gateway-user-password"

// ---- OTA firmware update (gateway only, E6) ----
// Any long random string. Without it the gateway builds with OTA switched off.
// scripts/ota_auth.py reads it from here for `pio run -e gateway_ota -t upload`.
#define OTA_PASSWORD "change-me-to-a-long-random-string"
