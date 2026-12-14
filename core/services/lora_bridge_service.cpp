#include "lora_bridge_service.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <ctime>

#include "debug.hpp"
#include "error.hpp"
#include "lora_wake.hpp"
#include "nrf_i2c.hpp"
#include "scheduler.hpp"
#include "timeutils.hpp"

extern Scheduler *system_scheduler;

namespace {

struct __attribute__((packed)) LoraGpsFrame {
	uint8_t  header;
	uint8_t  valid;
	int32_t  lat;
	int32_t  lon;
	uint32_t gpsEpoch;
	uint32_t hAcc;
	uint8_t  numSV;
	uint8_t  fixType;
	uint8_t  checksum;
};
static_assert(sizeof(LoraGpsFrame) == LoraBridgeService::kFrameSize,
              "LoraGpsFrame layout must match LoRaGPSData on the Feather side");

uint8_t xor_checksum(const uint8_t *data, std::size_t len) {
	uint8_t cs = 0;
	for (std::size_t i = 0; i < len; ++i) cs ^= data[i];
	return cs;
}

int32_t deg_to_e7(double deg) {
	if (std::isnan(deg) || std::isinf(deg)) return 0;
	double v = deg * 1.0e7;
	if (v >  2147483647.0)  return INT32_MAX;
	if (v < -2147483648.0)  return INT32_MIN;
	return static_cast<int32_t>(v >= 0.0 ? v + 0.5 : v - 0.5);
}

} // namespace


LoraBridgeService::LoraBridgeService()
	: Service(ServiceIdentifier::UNKNOWN, "LORABRIDGE") {
}

void LoraBridgeService::service_init() {
	DEBUG_INFO("LoraBridge: started, bus=%u addr=0x%02x frame=%u bytes",
	           (unsigned int)kI2cBus, (unsigned int)kSlaveAddress, (unsigned int)kFrameSize);
}

void LoraBridgeService::service_term() {
	if (m_tx_pending) {
		system_scheduler->cancel_task(m_task);
		m_tx_pending = false;
	}
	if (m_waiting_quiet_window) {
		system_scheduler->cancel_task(m_fallback_task);
		m_waiting_quiet_window = false;
	}
	m_copies_remaining = 0;
	m_argos_active = false;
	m_launch_time_ms = 0;
	lora_wake_deassert();
	DEBUG_INFO("LoraBridge: stopped");
}

bool LoraBridgeService::service_is_enabled() {
	return true;
}

unsigned int LoraBridgeService::service_next_schedule_in_ms() {
	return Service::SCHEDULE_DISABLED;
}

void LoraBridgeService::service_initiate() {
	service_complete();
}

void LoraBridgeService::notify_peer_event(ServiceEvent& event) {
	if (event.event_source == ServiceIdentifier::ARGOS_TX) {
		if (event.event_type == ServiceEventType::SERVICE_ACTIVE)
			m_argos_active = true;
		else if (event.event_type == ServiceEventType::SERVICE_INACTIVE)
			m_argos_active = false;
	}

	if (event.event_source == ServiceIdentifier::GNSS_SENSOR &&
	    event.event_type   == ServiceEventType::SERVICE_LOG_UPDATED) {
		DEBUG_INFO("LoraBridge: received GNSS_SENSOR/SERVICE_LOG_UPDATED, queuing frame");
		try {
			const GPSLogEntry& entry = std::get<GPSLogEntry>(event.event_data);
			start_tx(entry);
		} catch (const std::bad_variant_access&) {
			DEBUG_ERROR("LoraBridge: unexpected event_data variant on GNSS_SENSOR/SERVICE_LOG_UPDATED");
		}
	} else if (m_waiting_quiet_window &&
	           event.event_source == ServiceIdentifier::ARGOS_TX &&
	           event.event_type   == ServiceEventType::SERVICE_INACTIVE) {
		// Fin d'un burst Argos : fenetre calme de ~55 s devant nous, la TX LoRa
		// (~6 s a SF12) ne peut plus etre aveuglee par le PA Argos.
		unsigned int copy = kCopiesPerFrame - m_copies_remaining + 1;
		DEBUG_INFO("LoraBridge: Argos TX window closed, launching copy %u/%u now",
		           copy, (unsigned int)kCopiesPerFrame);
		system_scheduler->cancel_task(m_fallback_task);
		m_waiting_quiet_window = false;
		launch_tx();
	} else if (event.event_source == ServiceIdentifier::ARGOS_TX &&
	           event.event_type   == ServiceEventType::SERVICE_ACTIVE &&
	           m_launch_time_ms != 0) {
		// Diagnostic : un burst Argos qui demarre pendant la fenetre TX LoRa
		// presumee signifie que la synchronisation n'a pas suffi (burst
		// rapproche, time-sync, etc.) -> trame LoRa probablement corrompue.
		uint64_t since_launch = service_current_timer() - m_launch_time_ms;
		if (since_launch < kLoraTxWindowMs)
			DEBUG_WARN("LoraBridge: Argos burst started %lu ms after LoRa launch, "
			           "possible RF collision with LoRa frame",
			           (unsigned long)since_launch);
	}

	Service::notify_peer_event(event);
}

bool LoraBridgeService::read_slave_ack(uint8_t& ack) {
	ack = 0;
	try {
		NrfI2C::read(kI2cBus, kSlaveAddress, &ack, 1);
		return true;
	} catch (ErrorCode e) {
		DEBUG_WARN("LoraBridge: I2C ACK read failed err=%04x", (unsigned int)e);
		return false;
	}
}

void LoraBridgeService::start_tx(const GPSLogEntry& gps) {
	LoraGpsFrame f{};
	f.header   = kFrameHeader;
	f.valid    = gps.info.valid ? 1 : 0;
	f.lat      = deg_to_e7(gps.info.lat);
	f.lon      = deg_to_e7(gps.info.lon);

	// Epoch UTC (s). 0 = temps inconnu cote Linkit -> la Feather signalera un
	// age "inconnu" (A-) plutot qu'un age errone.
	//  - fix valide  : epoch du fix (sert aussi d'horodatage de la position).
	//  - pas de fix  : heure courante du RTC Linkit. Le Feather s'en sert comme
	//    horloge fiable pour calculer l'age du fix en cache (son propre compteur
	//    de veille millis() etant trop imprecis a travers le deep sleep).
	uint32_t epoch = 0;
	if (gps.info.valid && gps.info.year >= 2015) {
		std::time_t t = convert_epochtime(gps.info.year, gps.info.month, gps.info.day,
		                                  gps.info.hour, gps.info.min, gps.info.sec);
		if (t > 0)
			epoch = static_cast<uint32_t>(t);
	} else if (service_is_time_known()) {
		std::time_t t = service_current_time();
		if (t > 0)
			epoch = static_cast<uint32_t>(t);
	}
	f.gpsEpoch = epoch;

	f.hAcc     = gps.info.hAcc;
	f.numSV    = gps.info.numSV;
	f.fixType  = gps.info.fixType;
	f.checksum = xor_checksum(reinterpret_cast<const uint8_t*>(&f), kFrameSize - 1);

	DEBUG_INFO("LoraBridge: TX bus=%u addr=0x%02x valid=%u lat=%ld lon=%ld epoch=%lu hAcc_mm=%lu sv=%u fix=%u cs=0x%02x",
	           (unsigned int)kI2cBus, (unsigned int)kSlaveAddress,
	           (unsigned int)f.valid,
	           (long)f.lat, (long)f.lon, (unsigned long)f.gpsEpoch,
	           (unsigned long)f.hAcc,
	           (unsigned int)f.numSV, (unsigned int)f.fixType,
	           (unsigned int)f.checksum);

	// Si une TX precedente est encore en cours, l'annuler proprement.
	if (m_tx_pending) {
		system_scheduler->cancel_task(m_task);
		m_tx_pending = false;
		lora_wake_deassert();
	}
	if (m_waiting_quiet_window)
		system_scheduler->cancel_task(m_fallback_task);
	m_waiting_quiet_window = false;
	m_launch_time_ms = 0;

	std::memcpy(m_frame, &f, kFrameSize);
	m_copies_remaining = kCopiesPerFrame;

	// Ne pas envoyer tout de suite : chaque copie attend la fin d'un burst Argos
	// different pour partir dans la fenetre calme qui suit.
	// Le wake GPIO n'est asserte qu'au lancement (launch_tx) : la Feather
	// reste en deep sleep pendant l'attente. L'age du fix transmis reste exact
	// (calcule cote Feather a partir de gpsEpoch).
	wait_for_quiet_window();
}

void LoraBridgeService::wait_for_quiet_window() {
	if (m_copies_remaining == 0)
		return;

	m_waiting_quiet_window = true;
	unsigned int copy = kCopiesPerFrame - m_copies_remaining + 1;
	DEBUG_INFO("LoraBridge: copy %u/%u queued, waiting for end of next Argos burst "
	           "(timeout %u ms)",
	           copy, (unsigned int)kCopiesPerFrame, kArgosQuietTimeoutMs);
	m_fallback_task = system_scheduler->post_task_prio([this]() {
		unsigned int fallback_copy = kCopiesPerFrame - m_copies_remaining + 1;
		m_waiting_quiet_window = false;
		if (m_argos_active) {
			DEBUG_WARN("LoraBridge: quiet timeout expired during active Argos burst; "
			           "copy %u/%u remains queued",
			           fallback_copy, (unsigned int)kCopiesPerFrame);
			this->wait_for_quiet_window();
			return;
		}
		DEBUG_WARN("LoraBridge: no Argos TX activity within %u ms, "
		           "sending copy %u/%u anyway",
		           kArgosQuietTimeoutMs, fallback_copy,
		           (unsigned int)kCopiesPerFrame);
		this->launch_tx();
	}, "LoraBridgeArgosTimeout", Scheduler::DEFAULT_PRIORITY, kArgosQuietTimeoutMs);
}

// Demarre le dialogue I2C proprement dit (appele en fin de burst Argos, ou par
// le garde-fou si Argos est silencieux).
void LoraBridgeService::launch_tx() {
	if (m_copies_remaining == 0 || m_tx_pending)
		return;

	m_tx_pending    = true;
	m_frame_written = false;
	m_attempt       = 0;
	m_last_ack      = 0;
	m_launch_time_ms = service_current_timer();

	// 2.3 : reveil GPIO juste avant l'envoi (et plus pendant toute l'acquisition GPS).
	lora_wake_assert();

	// 2.2 : premiere tentative differee, non bloquante -> le scheduler (donc Argos)
	// n'est plus gele pendant le dialogue I2C/LoRa.
	m_task = system_scheduler->post_task_prio([this]() { this->tx_step(); },
	                                          "LoraBridgeTxStep",
	                                          Scheduler::DEFAULT_PRIORITY,
	                                          kFirstStepDelayMs);
}

// Phase ecriture : ecrit la trame (transaction I2C breve, non bloquante au sens
// scheduler) puis planifie la lecture d'ACK a +kPostWriteDelayMs. AUCUN
// PMU::delay_ms : le delai post-write est porte par le Scheduler, donc les autres
// taches (Argos, etc.) tournent pendant ce temps.
void LoraBridgeService::tx_step() {
	if (!m_tx_pending)
		return;

	// (Re)ecrire la trame si pas encore ecrite, ou tant que l'esclave n'a pas
	// confirme la mise en cache (ACK < 0x02).
	if (!m_frame_written || m_last_ack < kAckFixCached) {
		try {
			NrfI2C::write(kI2cBus, kSlaveAddress, m_frame, kFrameSize, false);
			m_frame_written = true;
		} catch (ErrorCode e) {
			DEBUG_WARN("LoraBridge: I2C write attempt %u/%u failed err=%04x",
			           m_attempt + 1, (unsigned int)kMaxTxAttempts, (unsigned int)e);
			m_frame_written = false;
		}
	}

	// Lecture de l'ACK differee (laisse a la Feather le temps de traiter la trame).
	m_task = system_scheduler->post_task_prio([this]() { this->tx_read_ack(); },
	                                          "LoraBridgeTxAck",
	                                          Scheduler::DEFAULT_PRIORITY,
	                                          kPostWriteDelayMs);
}

// Phase lecture : relit l'ACK et decide. Succes sur 0x02 (fix en cache Feather).
void LoraBridgeService::tx_read_ack() {
	if (!m_tx_pending)
		return;

	uint8_t ack = 0;
	if (read_slave_ack(ack))
		m_last_ack = ack;

	if (m_last_ack >= kAckFixCached ||
	    (m_frame[1] == 0 && m_last_ack >= kAckReady)) {
		DEBUG_INFO("LoraBridge: I2C delivered (ACK=0x%02x, attempt %u)",
		           (unsigned int)m_last_ack, m_attempt + 1);
		finish_tx(true);
		return;
	}

	m_attempt++;
	if (m_attempt >= kMaxTxAttempts) {
		DEBUG_ERROR("LoraBridge: I2C delivery failed after %u attempts "
		            "(Feather asleep? check wake wire J5 EXT1_GPIO3 -> Feather pin 5)",
		            (unsigned int)kMaxTxAttempts);
		finish_tx(false);
		return;
	}

	DEBUG_WARN("LoraBridge: I2C write OK but ACK=0x%02x (expected 0x%02x), retry %u/%u",
	           (unsigned int)m_last_ack, (unsigned int)kAckFixCached,
	           m_attempt, (unsigned int)kMaxTxAttempts);

	// Re-planifier la prochaine tentative sans bloquer le scheduler.
	m_task = system_scheduler->post_task_prio([this]() { this->tx_step(); },
	                                          "LoraBridgeTxStep",
	                                          Scheduler::DEFAULT_PRIORITY,
	                                          kRetryDelayMs);
}

void LoraBridgeService::finish_tx(bool delivered) {
	unsigned int copy = kCopiesPerFrame - m_copies_remaining + 1;
	m_tx_pending = false;
	m_launch_time_ms = 0;
	lora_wake_deassert();

	if (m_copies_remaining > 0)
		m_copies_remaining--;

	if (m_copies_remaining > 0) {
		DEBUG_INFO("LoraBridge: copy %u/%u %s, scheduling next copy "
		           "after next Argos burst",
		           copy, (unsigned int)kCopiesPerFrame,
		           delivered ? "delivered" : "failed");
		wait_for_quiet_window();
	} else {
		DEBUG_INFO("LoraBridge: copy %u/%u %s, sequence complete",
		           copy, (unsigned int)kCopiesPerFrame,
		           delivered ? "delivered" : "failed");
	}
}
