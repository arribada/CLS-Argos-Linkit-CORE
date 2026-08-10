#include "lora_wake.hpp"

#include "bsp.hpp"
#include "gpio.hpp"

void lora_wake_assert() {
	GPIOPins::set(LORA_WAKE_PIN);
}

void lora_wake_deassert() {
	GPIOPins::clear(LORA_WAKE_PIN);
}
