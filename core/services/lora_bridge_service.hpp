#pragma once

#include <cstdint>

#include "messages.hpp"
#include "service.hpp"

/**
 * \brief Forwards the last GPS fix over I2C to an external LoRa transmitter.
 *
 * The bridge listens to all peer service events and, whenever the on-board
 * GNSS service publishes a SERVICE_LOG_UPDATED event, packs the fix into a
 * fixed-size 21-byte frame (see LoRaGPSData in LoraSender.ino) and pushes it
 * over the on-board I2C bus to the Adafruit Feather M0 RFM9x running as an
 * I2C slave at address 0x42.
 *
 * lora_wake_assert() is called just before the I2C transfer so the Feather
 * can exit deep sleep. After the frame is accepted (I2C ACK 0x02), lora_wake_deassert()
 * releases the wake line. LoRa TX on the Feather proceeds independently.
 */
class LoraBridgeService : public Service {
public:
	// I2C bus index used to reach the LoRa peer. Matches ONBOARD_I2C_BUS in
	// ports/nrf52840/bsp/gentracker_v1.0/bsp.hpp (TWIM1, SCL=P0.15 SDA=P0.27).
	static constexpr uint8_t  kI2cBus        = 1;
	// 7-bit slave address expected by the Feather sketch
	static constexpr uint8_t  kSlaveAddress  = 0x42;
	// Magic header byte that the Feather uses to validate inbound frames
	static constexpr uint8_t  kFrameHeader   = 0xAA;
	// Total wire frame size, must equal sizeof(LoRaGPSData) on the Feather
	static constexpr uint8_t  kFrameSize     = 21;

	// ACK bytes returned by the Feather on an I2C read (requestEvent).
	static constexpr uint8_t  kAckReady     = 0x01;
	static constexpr uint8_t  kAckFixCached  = 0x02;

	// Retry I2C write + ACK read until the Feather confirms the fix is cached (ACK 0x02).
	// Budget court (~25 tentatives x 600 ms ~= 15 s) reparti en arriere-plan via
	// le Scheduler : le prochain fix/ping reprendra de toute facon. Surtout, plus
	// aucune attente bloquante ne peut geler le scheduler (donc Argos).
	static constexpr unsigned int kMaxTxAttempts = 25;
	static constexpr unsigned int kRetryDelayMs  = 500;
	static constexpr unsigned int kPostWriteDelayMs = 100;
	// Delai avant la premiere tentative : laisse a la Feather le temps de sortir
	// de deep sleep apres l'assertion du wake GPIO.
	static constexpr unsigned int kFirstStepDelayMs = 150;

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
	void tx_step();      // phase ecriture (puis planifie tx_read_ack a +kPostWriteDelayMs)
	void tx_read_ack();  // phase lecture ACK (planifiee, jamais bloquante)
	void finish_tx();
	bool read_slave_ack(uint8_t& ack);

	// Etat de la TX I2C asynchrone (non bloquante).
	uint8_t               m_frame[kFrameSize];
	bool                  m_tx_pending    = false;
	bool                  m_frame_written = false;
	unsigned int          m_attempt       = 0;
	uint8_t               m_last_ack      = 0;
	Scheduler::TaskHandle m_task;
};
