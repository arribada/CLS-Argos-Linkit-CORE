#pragma once

#include <cstdint>

#include "messages.hpp"
#include "service.hpp"

#ifndef LORA_COPIES_PER_FRAME
#define LORA_COPIES_PER_FRAME 2
#endif

/**
 * \brief Forwards the last GPS fix over I2C to an external LoRa transmitter.
 *
 * The bridge listens to all peer service events and, whenever the on-board
 * GNSS service publishes a SERVICE_LOG_UPDATED event, packs the fix into a
 * fixed-size 21-byte frame (see LoRaGPSData in LoraSender.ino) and pushes it
 * over the on-board I2C bus to the Adafruit Feather M0 RFM9x running as an
 * I2C slave at address 0x42.
 *
 * Each frame is transferred twice, immediately after two consecutive Argos
 * bursts, to improve delivery probability without transmitting during Argos.
 * lora_wake_assert() is called just before each I2C transfer so the Feather
 * can exit deep sleep. After the frame is accepted (I2C ACK 0x02),
 * lora_wake_deassert() releases the wake line. LoRa TX proceeds independently.
 */
class LoraBridgeService : public Service {
public:
	// I2C bus index used to reach the LoRa peer. Matches EXT_I2C_BUS in
	// ports/nrf52840/bsp/gentracker_v1.0/bsp.hpp : TWIM0, SCL=P1.13 (J5
	// EXT1_GPIO2), SDA=P1.14 (J5 EXT1_GPIO1). External bus dedicated to the
	// Feather, isolated from the Argos DAC MCP4716 and the BMX160, which stay
	// alone on TWIM1. (Previously kI2cBus=1 / TWIM1 via the MS5803 footprint.)
	static constexpr uint8_t  kI2cBus        = 0;
	// 7-bit slave address expected by the Feather sketch
	static constexpr uint8_t  kSlaveAddress  = 0x42;
	// Magic header byte that the Feather uses to validate inbound frames
	static constexpr uint8_t  kFrameHeader   = 0xAA;
	// Total wire frame size, must equal sizeof(LoRaGPSData) on the Feather
	static constexpr uint8_t  kFrameSize     = 21;

	// ACK bytes returned by the Feather on an I2C read (requestEvent).
	// 0x00 = last frame rejected (size/header/checksum) -> retry.
	// The ACK is computed by the Feather in its receive ISR, on the frame that
	// was just received: 0x02 guarantees that THIS frame was accepted.
	static constexpr uint8_t  kAckReady      = 0x01;
	static constexpr uint8_t  kAckFixCached  = 0x02;

	// Retry I2C write + ACK read until the Feather confirms the fix is cached (ACK 0x02).
	// Short budget (~25 attempts x 600 ms ~= 15 s) spread in the background via
	// the Scheduler: the next fix/ping will take over anyway. Above all, no
	// blocking wait can freeze the scheduler (hence Argos) any more.
	static constexpr unsigned int kMaxTxAttempts = 25;
	static constexpr unsigned int kRetryDelayMs  = 500;
	static constexpr unsigned int kPostWriteDelayMs = 100;
	// Delay before the first attempt: gives the Feather time to leave deep
	// sleep after the wake GPIO is asserted.
	static constexpr unsigned int kFirstStepDelayMs = 150;

	// Argos anti-interference synchronisation: the Argos burst (~401 MHz,
	// 350 mW, every ~60 s) blinds the LoRa receiver at short range and
	// corrupts the SF12 frame (~6 s on air). We therefore wait for the end of
	// the next burst (ARGOS_TX SERVICE_INACTIVE) before pushing the I2C frame:
	// the Feather's LoRa TX then goes out in the ~55 s quiet window.
	// Fallback if Argos does not transmit (service off, no event): the frame
	// is sent anyway after this delay (> one burst period).
	static constexpr unsigned int kArgosQuietTimeoutMs = 75000;
	// Number of LoRa copies requested for each GPS entry. Each copy is launched
	// after the end of a different Argos burst.
	static constexpr uint8_t kCopiesPerFrame = LORA_COPIES_PER_FRAME;
	static_assert(kCopiesPerFrame > 0, "At least one LoRa copy is required");
	// Assumed LoRa TX window after launch_tx(): I2C exchange (~0.3-15 s with
	// retries) + SF12/BW62.5 frame (~6.6 s on air). Diagnostic only: if an
	// Argos burst starts inside this window, it is logged.
	static constexpr unsigned int kLoraTxWindowMs = 12000;

	LoraBridgeService();

	void notify_peer_event(ServiceEvent& event) override;

protected:
	void         service_init() override;
	void         service_term() override;
	bool         service_is_enabled() override;
	unsigned int service_next_schedule_in_ms() override;
	void         service_initiate() override;

private:
	void start_tx(const GPSLogEntry& gps);
	void wait_for_quiet_window();
	void launch_tx();    // starts the I2C exchange (wake + scheduled tx_step)
	void tx_step();      // write phase (then schedules tx_read_ack at +kPostWriteDelayMs)
	void tx_read_ack();  // ACK read phase (scheduled, never blocking)
	void finish_tx(bool delivered);
	bool read_slave_ack(uint8_t& ack);

	// State of the asynchronous (non-blocking) I2C TX.
	uint8_t               m_frame[kFrameSize];
	bool                  m_tx_pending    = false;
	bool                  m_frame_written = false;
	unsigned int          m_attempt       = 0;
	uint8_t               m_last_ack      = 0;
	Scheduler::TaskHandle m_task;

	// Copies left to launch, including the current one if m_tx_pending=true.
	uint8_t               m_copies_remaining = 0;
	// Waiting for the end of the next Argos burst before each copy.
	bool                  m_waiting_quiet_window = false;
	Scheduler::TaskHandle m_fallback_task;
	// Last observed state of the Argos service. Prevents the fallback from
	// launching a copy during a burst if its timeout expires at the wrong time.
	bool                  m_argos_active = false;
	// Timestamp (system timer, ms) of the last launch_tx(), used to diagnose
	// Argos burst / LoRa TX collisions.
	uint64_t              m_launch_time_ms = 0;
};
