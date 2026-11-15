// WidgetBox hashNoise, #included by layer.frag. Identical to wb::detail::hashNoise
// (src/core/effects.cpp): a PCG integer hash, every + and * wrapping modulo 2^32 (GLSL uint
// arithmetic wraps), the top 24 bits returned as a float in [0, 1), exactly.

uint wbPcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float hashNoise(uint x, uint y, uint seed) {
    return float(wbPcg(x + wbPcg(y + wbPcg(seed))) >> 8u) * (1.0 / 16777216.0);
}
