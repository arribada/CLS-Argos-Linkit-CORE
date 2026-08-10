#pragma once

// Active-high wake line to the external LoRa Feather (J5 GPIO1 / nRF P1.14).
void lora_wake_assert();
void lora_wake_deassert();
