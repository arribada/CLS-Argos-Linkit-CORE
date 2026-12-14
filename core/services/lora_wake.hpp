#pragma once

// Active-high wake line to the external LoRa Feather (J5 EXT1_GPIO3 / nRF P1.01).
// No-ops on boards whose BSP does not define LORA_WAKE_PIN (e.g. Horizon).
void lora_wake_assert();
void lora_wake_deassert();
