// The retransmission timeout (see tcp_timer.h)
#include "tcp/tcp_timer.h"

#include <cstdint>

namespace netstack::tcp::detail {

constexpr std::uint32_t GRANULARITY = 1;	// G: the clock counts milliseconds

} // namespace netstack::tcp::detail

namespace netstack::tcp {

RtoEstimator::RtoEstimator(const RtoLimits &limits) : limits_{limits}, rto_{within_limits(limits.initial)}
{
}

std::uint32_t RtoEstimator::within_limits(const std::uint32_t rto) const
{
	return rto < limits_.min ? limits_.min : rto > limits_.max ? limits_.max : rto;
}

void RtoEstimator::on_sample(const std::uint32_t round_trip)
{
	namespace detail = netstack::tcp::detail;
	if (!has_sample_) {
		smoothed_eighths_ = round_trip * 8;	// SRTT = R
		variation_quarters_ = round_trip * 2;	// RTTVAR = R/2
		has_sample_ = true;
	} else {
		// RTTVAR = 3/4 RTTVAR + 1/4 |SRTT - R|, then SRTT = 7/8 SRTT + 1/8 R
		const std::uint32_t smoothed = smoothed_eighths_ / 8;
		const std::uint32_t deviation = smoothed > round_trip ? smoothed - round_trip : round_trip - smoothed;
		variation_quarters_ = variation_quarters_ - variation_quarters_ / 4 + deviation;
		smoothed_eighths_ = smoothed_eighths_ - smoothed_eighths_ / 8 + round_trip;
	}
	const std::uint32_t spread = variation_quarters_ > detail::GRANULARITY ? variation_quarters_ : detail::GRANULARITY;
	rto_ = within_limits(smoothed_eighths_ / 8 + spread);
}

void RtoEstimator::back_off()
{
	rto_ = rto_ > limits_.max / 2 ? limits_.max : within_limits(rto_ * 2);
}

void RtoEstimator::set_rto(const std::uint32_t rto)
{
	rto_ = within_limits(rto);
}

} // namespace netstack::tcp
