#pragma once

// The retransmission timeout of a TCP connection (RFC 6298): the smoothed
// round-trip time (SRTT) and its variation (RTTVAR) from samples, the RTO
// SRTT + 4 RTTVAR within [min_rto, max_rto] (1 ms clock granularity),
// doubled on every expiry (back-off) up to max_rto. Which segments may be
// timed (Karn's rule: never a retransmitted one) is the connection's
// concern; this only does the arithmetic. Times in milliseconds.
//
//   netstack::tcp::RtoEstimator rto{{.initial = 1000, .min = 200, .max = 60000}};
//   rto.on_sample(measured);
//   ... timer runs for rto.rto() ...; on expiry: rto.back_off();

#include <cstdint>

namespace netstack::tcp {

struct RtoLimits {
	std::uint32_t initial = 0;	// until the first sample
	std::uint32_t min = 0;
	std::uint32_t max = 0;
};

class RtoEstimator {
public:
	explicit RtoEstimator(const RtoLimits &limits);

	// A round-trip time measured on a segment sent once (RFC 6298 §2.2, §2.3)
	void on_sample(std::uint32_t round_trip);

	// The timer expired: RTO doubled, up to max (§5.5)
	void back_off();

	// Set the RTO (§5.7: 3 s once the handshake is done if the SYN was
	// retransmitted and no sample came), within the limits
	void set_rto(std::uint32_t rto);

	[[nodiscard]] std::uint32_t rto() const { return rto_; }
	[[nodiscard]] bool has_sample() const { return has_sample_; }
	[[nodiscard]] std::uint32_t smoothed_round_trip() const { return smoothed_eighths_ / 8; }
	[[nodiscard]] std::uint32_t round_trip_variation() const { return variation_quarters_ / 4; }

private:
	[[nodiscard]] std::uint32_t within_limits(std::uint32_t rto) const;

	RtoLimits limits_;
	std::uint32_t rto_;
	std::uint32_t smoothed_eighths_ = 0;	// SRTT * 8 (alpha = 1/8 in integers)
	std::uint32_t variation_quarters_ = 0;	// RTTVAR * 4 (beta = 1/4), so also K * RTTVAR
	bool has_sample_ = false;
};

} // namespace netstack::tcp
