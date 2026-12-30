#pragma once

// The key Ubuntu signs its archive with: "Ubuntu Archive Automatic Signing
// Key (2018)", F6ECB3762474EDA9D21B7022871920D1991BC93C, RSA of 4096 bits,
// from ubuntu-keyring. The host test ubuntu makes the fingerprint from
// these numbers again.

#include <cstdint>
#include <string_view>

namespace pkg::ubuntu::archive_key {

constexpr std::uint32_t CREATED = 1537196506;	// part of the fingerprint
constexpr std::uint64_t KEY_ID = 0x871920D1991BC93C;
constexpr std::uint32_t EXPONENT = 65537;
constexpr std::string_view MODULUS =
	"effc6c72b71fcb7125d8b8cd0cc0aa236c1c9ef35b341b59c4c7e973e95014a485199db92a7570470be770ac64bf09e7"
	"8bb808cf44b53c028c44fe38ef655a7cc4518458761d925a97199fe025f3f97777c8501b591d910997c07c9bda4c1dff"
	"c041076c0be6338b3486e6de4c867a2dc34e382d7b5d104931dade89cf4386ae1fb9228c6a5fba598aae82bf5f41a216"
	"948a828c769ec44ba4587cdee897a1d22c596b317b557e1fe28e937d8f766154655e442f2428742c2793e421b9afc418"
	"9487b48999f654c7421084d31a0c75df75900636d9e1cf335179bd45a8d2d2564ad2fcf9ec010ccc846d410e6d953921"
	"7ae2379b2977df16a3392d74504dea932ec8d46dbaea47ab3f1823bc505ee37d48fa23bb5a2f2826b073bf243e23a4a4"
	"42d206e95017da889c8bbee7a9c77916a2a2f7b0dd0b865308f34f9f03b193be83b1e2da6a565ce513a4da8d8bbe8df5"
	"b74293854b97b010c74bdba873c6c660fe0799bd36c0adc3fe3ac24a46686fe24368e80c9dc8743fdd957f7f75fd993d"
	"ff48f2db25aba6920a7763377ab793de06ef99424fe637958d36e6a284d115ee595bd5986f634171bbd05577f04d974a"
	"f3bb1a77ac88a70764d7d920a0ef0139c579305ee43fd9e4c3134bf41e51a7b64b998c6a300d99311d9412c5954ecdd6"
	"42455697fd61052e929ad80429c39449ad0e2867f39f89f5f22733f6ee8d37c1";

} // namespace pkg::ubuntu::archive_key
