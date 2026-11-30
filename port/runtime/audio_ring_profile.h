#pragma once

/* The guest writes directly to the mapped ring. Sample all channels before
 * consumption to distinguish an empty ring from a nonempty, unselected slot. */
static int port_audio_slot_has_pcm(const float* slot, unsigned samples)
{
    for (unsigned i = 0; i < samples; ++i) {
        if (slot[i] != 0.0f) return 1;
    }
    return 0;
}

static void port_audio_profile_ring(unsigned port, const AudioPortSlot* state, unsigned current)
{
    static unsigned observations[CELL_AUDIO_PORT_MAX][3];
    static int enabled = -1;
    if (enabled < 0) enabled = getenv("PORT_AUDIO_RING_PROFILE") != NULL;
    if (!enabled) return;
    const unsigned samples = (unsigned)state->param.nChannel * CELL_AUDIO_BLOCK_SAMPLES;
    unsigned kind = 0;
    if (port_audio_slot_has_pcm(state->buffer + current * samples, samples)) {
        kind = 2;
    } else {
        for (unsigned i = 0; i < state->param.nBlock; ++i) {
            if (i != current && port_audio_slot_has_pcm(state->buffer + i * samples, samples)) {
                kind = 1;
                break;
            }
        }
    }
    unsigned* bins = observations[port];
    ++bins[kind];
    if (bins[0] + bins[1] + bins[2] == 375) {
        fprintf(stderr, "[audio-source] port=%u ea=%08X ridx=%08X blocks=%llu sequence=%llu empty=%u other=%u current=%u\n",
                port, (unsigned)state->port_addr, (unsigned)state->read_idx_addr,
                (unsigned long long)state->param.nBlock, (unsigned long long)state->read_index,
                bins[0], bins[1], bins[2]);
        memset(bins, 0, 3 * sizeof(*bins));
    }
}
