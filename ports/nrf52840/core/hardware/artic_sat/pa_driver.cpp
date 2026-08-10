#include "pa_driver.hpp"
#include "error.hpp"
#include "bsp.hpp"
#include "gpio.hpp"
#include "nrf_i2c.hpp"
#include "pmu.hpp"
#include "debug.hpp"

namespace {

constexpr unsigned int MCP4716_I2C_RETRIES     = 5;
constexpr unsigned int MCP4716_I2C_RETRY_DELAY_MS = 20;

// Compteur de bascules vers le PA de secours RFPA133 (gain GPIO approximatif vs
// DAC calibre). Permet de quantifier en post-mission la perte de portee Argos
// due aux glitches I2C du MCP4716 (audit error_code=31 / I2C_COMMS_ERROR).
unsigned int g_rfpa133_fallback_count = 0;

void note_rfpa133_fallback(const char *reason, unsigned int mW) {
	g_rfpa133_fallback_count++;
	DEBUG_WARN("MCP47X6: RFPA133 fallback (%s) @ %u mW, total=%u",
	           reason, mW, g_rfpa133_fallback_count);
}

// Avale TOUTES les exceptions (ErrorCode et autres) : un glitch I2C du MCP4716
// ne doit jamais remonter jusqu'au catch (ErrorCode) de la boucle principale
// (ports/nrf52840/main.cpp), qui ferait basculer la carte en ErrorState
// (error_code=31 = I2C_COMMS_ERROR) puis OffState en pleine mission.
bool mcp4716_i2c_write(const uint8_t *buffer, unsigned int length) {
	for (unsigned int attempt = 1; attempt <= MCP4716_I2C_RETRIES; ++attempt) {
		try {
			NrfI2C::write(MCP4716_DEVICE, MCP4716_I2C_ADDR, buffer, length, false);
			return true;
		} catch (...) {
			if (attempt < MCP4716_I2C_RETRIES) {
				PMU::delay_ms(MCP4716_I2C_RETRY_DELAY_MS);
			}
		}
	}
	DEBUG_WARN("MCP47X6: I2C write failed after %u attempts (addr=0x%02x len=%u)",
	           MCP4716_I2C_RETRIES, (unsigned int)MCP4716_I2C_ADDR, length);
	return false;
}

} // namespace


PADriver::PADriver() {
#if NO_ARGOS_PA_GAIN_CTRL == 1
	m_interface = new DummyPA();
#else
	try {
		DEBUG_TRACE("Checking for MCP4716...");
		m_interface = new MCP47X6();
		DEBUG_TRACE("MCP4716 found");
	} catch (...) {
		DEBUG_TRACE("MCP4716 not found - using RFPA133");
		m_interface = new RFPA133();
	}
#endif
}

PADriver::~PADriver() {
	delete m_interface;
}

void PADriver::shutdown(void) {
#if NO_ARGOS_PA_GAIN_CTRL == 1
	DummyPA::shutdown();
#else
	if (!MCP47X6::shutdown()) {
		RFPA133::shutdown();
	}
#endif
}

void PADriver::set_output_power(unsigned int mW) {
	try {
		m_interface->set_output_power(mW);
	} catch (...) {
		note_rfpa133_fallback("set_output_power exception", mW);
		RFPA133().set_output_power(mW);
	}
}

#if NO_ARGOS_PA_GAIN_CTRL == 0

RFPA133::RFPA133() {
}

void RFPA133::set_output_power(unsigned int mW) {
	if (mW <= 1) {
		GPIOPins::clear(BSP::GPIO::GPIO_G8_33);
		GPIOPins::clear(BSP::GPIO::GPIO_G16_33);
	} else if (mW <= 6) {
		GPIOPins::set(BSP::GPIO::GPIO_G8_33);
		GPIOPins::clear(BSP::GPIO::GPIO_G16_33);
	} else if (mW <= 40) {
		GPIOPins::clear(BSP::GPIO::GPIO_G8_33);
		GPIOPins::set(BSP::GPIO::GPIO_G16_33);
	} else {
		GPIOPins::set(BSP::GPIO::GPIO_G8_33);
		GPIOPins::set(BSP::GPIO::GPIO_G16_33);
	}
}

void RFPA133::shutdown(void) {
	GPIOPins::clear(BSP::GPIO::GPIO_G8_33);
	GPIOPins::clear(BSP::GPIO::GPIO_G16_33);
}

void MCP47X6::set_level_with_fallback(uint16_t level, unsigned int mW) {
	if (set_level(level)) {
		return;
	}
	note_rfpa133_fallback("DAC write failed", mW);
	RFPA133().set_output_power(mW);
}

void MCP47X6::set_output_power(unsigned int mW) {

	if (mW == 0) {
		if (!shutdown()) {
			RFPA133::shutdown();
		}
		return;
	}

	// Try to look up from the calibration file
	try {
		unsigned int dac_value = (unsigned int)m_cal.read(mW);
		DEBUG_TRACE("MCP47X6::set_output_power: using calibration value %u @ %u mW", dac_value, mW);
		set_level_with_fallback(dac_value, mW);
		return;
	} catch (...) {
		DEBUG_TRACE("MCP47X6::set_output_power: missing calibration point @ %u mW", mW);
	}

	// Use defaults where no calibration file is present
	if (mW <= 3) {
		set_level_with_fallback(2569, mW);
	} else if (mW <= 5) {
		set_level_with_fallback(2570, mW);
	} else if (mW <= 40) {
		set_level_with_fallback(2589, mW);
	} else if (mW <= 50) {
		set_level_with_fallback(2595, mW);
	} else if (mW <= 200) {
		set_level_with_fallback(2678, mW);
	} else if (mW <= 350) {
		set_level_with_fallback(2761, mW);
	} else if (mW <= 500) {
		set_level_with_fallback(2844, mW);
	} else if (mW <= 750) {
		set_level_with_fallback(2983, mW);
	} else if (mW <= 1000) {
		set_level_with_fallback(3121, mW);
	} else {
		set_level_with_fallback(3398, mW);
	}
}

void MCP47X6::calibration_write(const double value, const unsigned int offset) {
	if (offset == 0) { // 0=>reset
		m_cal.reset();
	} else if (offset == 1) { // 1=>save
		m_cal.save();
	} else { // DAC value for given power in mW
		m_cal.write(offset, value);
	}
}

void MCP47X6::calibration_save(bool force) {
	m_cal.save(force);
}

void MCP47X6::set_vref(uint8_t vref) {
	m_config_reg = (m_config_reg & MCP47X6_VREF_MASK) | (vref & ~MCP47X6_VREF_MASK);
}

void MCP47X6::set_gain(uint8_t gain) {
	m_config_reg = (m_config_reg & MCP47X6_GAIN_MASK) | (gain & ~MCP47X6_GAIN_MASK);
}

bool MCP47X6::set_level(uint16_t level) {
	uint8_t xfer[3];
	DEBUG_TRACE("MCP47X6::set_level: Set DAC level to %hu", level);
	xfer[0] = (m_config_reg | MCP47X6_CMD_VOLALL) & MCP47X6_PWRDN_MASK;
	xfer[1] = (uint8_t)(level >> 4);
	xfer[2] = (uint8_t)(level << 4);
	return mcp4716_i2c_write(xfer, sizeof(xfer));
}

bool MCP47X6::shutdown(void) {
	uint8_t xfer[1];
	DEBUG_TRACE("MCP47X6::shutdown: Shutdown DAC");
	xfer[0] = MCP47X6_CMD_VOLCONFIG | MCP47X6_PWRDN_500K;
	return mcp4716_i2c_write(xfer, sizeof(xfer));
}

MCP47X6::MCP47X6() : Calibratable("MCP47X6"), m_cal(Calibration("MCP47X6")), m_config_reg(0) {
	set_vref(MCP47X6_VREF_VREFPIN);
	set_gain(MCP47X6_GAIN_1X);
	if (!shutdown()) {
		throw ErrorCode::I2C_COMMS_ERROR;
	}
}

MCP47X6::~MCP47X6() {
}

#endif
