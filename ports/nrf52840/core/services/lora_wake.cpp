#include "lora_wake.hpp"

#include "bsp.hpp"
#include "gpio.hpp"

void lora_wake_assert() {
#ifdef LORA_WAKE_PIN
	GPIOPins::set(LORA_WAKE_PIN);
#endif
}

void lora_wake_deassert() {
#ifdef LORA_WAKE_PIN
	GPIOPins::clear(LORA_WAKE_PIN);
#endif
}
