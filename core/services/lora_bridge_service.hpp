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
	// EXT1_GPIO2), SDA=P1.14 (J5 EXT1_GPIO1). Bus externe dedie a la Feather,
	// isole du DAC Argos MCP4716 et du BMX160 qui restent seuls sur TWIM1.
	// (Anciennement kI2cBus=1 / TWIM1 via l'empreinte MS5803.)
	static constexpr uint8_t  kI2cBus        = 0;
	// 7-bit slave address expected by the Feather sketch
	static constexpr uint8_t  kSlaveAddress  = 0x42;
	// Magic header byte that the Feather uses to validate inbound frames
	static constexpr uint8_t  kFrameHeader   = 0xAA;
	// Total wire frame size, must equal sizeof(LoRaGPSData) on the Feather
	static constexpr uint8_t  kFrameSize     = 21;

	// ACK bytes returned by the Feather on an I2C read (requestEvent).
	// 0x00 = derniere trame rejetee (taille/en-tete/checksum) -> retry.
	// L'ACK est calcule par la Feather dans son ISR de reception, sur la trame
	// qui vient d'etre recue : 0x02 garantit que CETTE trame a ete acceptee.
	static constexpr uint8_t  kAckReady      = 0x01;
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

	// Synchronisation anti-interference Argos : le burst Argos (~401 MHz,
	// 350 mW, toutes les ~60 s) aveugle le recepteur LoRa a courte distance et
	// corrompt la trame SF12 (~6 s d'antenne). On attend donc la fin du
	// prochain burst (SERVICE_INACTIVE de ARGOS_TX) avant de pousser la trame
	// I2C : la TX LoRa de la Feather part dans la fenetre calme de ~55 s.
	// Garde-fou si Argos n'emet pas (service off, pas d'evenement) : envoi
	// force apres ce delai (> une periode de burst).
	static constexpr unsigned int kArgosQuietTimeoutMs = 75000;
	// Nombre de copies LoRa demandees pour chaque entree GPS. Chaque copie est
	// lancee apres la fin d'un burst Argos different.
	static constexpr uint8_t kCopiesPerFrame = LORA_COPIES_PER_FRAME;
	static_assert(kCopiesPerFrame > 0, "At least one LoRa copy is required");
	// Fenetre TX LoRa presumee apres launch_tx() : dialogue I2C (~0,3-15 s si
	// retries) + trame SF12/BW62.5 (~6,6 s d'antenne). Sert uniquement au
	// diagnostic : si un burst Argos demarre dans cette fenetre, on le logge.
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
	void launch_tx();    // demarre le dialogue I2C (wake + tx_step planifie)
	void tx_step();      // phase ecriture (puis planifie tx_read_ack a +kPostWriteDelayMs)
	void tx_read_ack();  // phase lecture ACK (planifiee, jamais bloquante)
	void finish_tx(bool delivered);
	bool read_slave_ack(uint8_t& ack);

	// Etat de la TX I2C asynchrone (non bloquante).
	uint8_t               m_frame[kFrameSize];
	bool                  m_tx_pending    = false;
	bool                  m_frame_written = false;
	unsigned int          m_attempt       = 0;
	uint8_t               m_last_ack      = 0;
	Scheduler::TaskHandle m_task;

	// Copies restant a lancer, copie courante incluse si m_tx_pending=true.
	uint8_t               m_copies_remaining = 0;
	// Attente de la fin du prochain burst Argos avant chaque copie.
	bool                  m_waiting_quiet_window = false;
	Scheduler::TaskHandle m_fallback_task;
	// Dernier etat observe du service Argos. Empeche le garde-fou de lancer une
	// copie pendant un burst si son timeout expire au mauvais moment.
	bool                  m_argos_active = false;
	// Horodatage (timer systeme, ms) du dernier launch_tx(), pour le
	// diagnostic de collision burst Argos / TX LoRa.
	uint64_t              m_launch_time_ms = 0;
};
