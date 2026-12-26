#pragma once
// Cubase 15.0.30 exposes eight send slots per channel. All routing,
// automation, and comparison paths use the same host capacity.
inline constexpr int bridgeSendSlotBound() noexcept { return 8; }
