/* One opt-in PERF window. Run the original cold-cache decode for every packet.
 * Keep the last live bytes of each guest index in the preceding packet, including
 * indices evicted from its 32-slot decode cache. Time only the field conversions
 * on private copies. No sampled timing or sample data is used to render. */
enum { PORT_PROBE_REFERENCES = 256, PORT_PROBE_BUCKETS = 512 };
typedef struct {
    u16 buckets[PORT_PROBE_BUCKETS];
    u16 count;
    PortDecodedVertex entries[PORT_PROBE_REFERENCES];
} PortPacketSamples;

static struct {
    PortPacketSamples packets[2];
    unsigned current;
    u32 tail_indices[PORT_VERTEX_CACHE_SLOTS], tail_valid;
    u64 references, continuations, cold_vertices, repeats, retained, mutable, wrapped;
    double retained_seconds, other_seconds;
} port_packet_probe;

static PortDecodedVertex* port_probe_lookup(PortPacketSamples* samples, u32 index, int insert)
{
    unsigned bucket = (index * 2654435761u) >> 23;
    while (samples->buckets[bucket]) {
        PortDecodedVertex* vertex = &samples->entries[samples->buckets[bucket] - 1];
        if (vertex->index == index) return vertex;
        bucket = (bucket + 1) % PORT_PROBE_BUCKETS;
    }
    if (!insert) return NULL;
    PortDecodedVertex* vertex = &samples->entries[samples->count++];
    vertex->index = index;
    samples->buckets[bucket] = samples->count;
    return vertex;
}

static int port_probe_has_wrapped_span(const PortIndexedVertices* cache, u32 index)
{
    for (unsigned i = 0; i < cache->span_count; ++i) {
        const PortVertexSpan* span = &cache->spans[i];
        if (span->base_ea + index * span->stride > UINT32_MAX - (span->bytes - 1)) return 1;
    }
    return 0;
}

static __declspec(noinline) void port_probe_decode_batch(const PortIndexedVertices* cache, const rsx_state* state,
                                                        PortDecodedVertex* const* vertices, unsigned count,
                                                        unsigned fields)
{
    for (unsigned v = 0; v < count; ++v) {
        for (unsigned f = 0; f < fields; ++f)
            port_decode_vertex_field(state, &cache->fields[f], vertices[v]);
    }
    _ReadWriteBarrier();
}

static double port_probe_decode_seconds(const PortIndexedVertices* cache, const rsx_state* state,
                                        PortDecodedVertex* const* vertices, unsigned count)
{
    if (!count || !cache->field_count) return 0;
    const unsigned repeats = 16;
    const double start = perf_now();
    for (unsigned i = 0; i < repeats; ++i) port_probe_decode_batch(cache, state, vertices, count, 0);
    const double middle = perf_now();
    for (unsigned i = 0; i < repeats; ++i) port_probe_decode_batch(cache, state, vertices, count, cache->field_count);
    const double end = perf_now();
    return ((end - middle) - (middle - start)) / repeats;
}

static u32 port_probe_vertex_packet(PortIndexedVertices* cache, const rsx_state* state, u32 first, u32 count,
                                    VPSlot* vertices, u32* indices, u32 base, const u8* local, unsigned width,
                                    int continuation)
{
    PortPacketSamples* prior = &port_packet_probe.packets[port_packet_probe.current];
    port_packet_probe.current ^= 1;
    PortPacketSamples* now = &port_packet_probe.packets[port_packet_probe.current];
    memset(now->buckets, 0, sizeof(now->buckets));
    now->count = 0;
    PortDecodedVertex* retained[PORT_PROBE_REFERENCES];
    PortDecodedVertex* other[PORT_PROBE_REFERENCES];
    unsigned retained_count = 0, other_count = 0;
    u32 written = 0, touched = 0;
    cache->valid = 0;
    for (u32 k = 0; k < count; ++k) {
        u32 index = local ? port_read_local_index(local, first + k, width) : read_guest_index(state, first + k);
        unsigned slot = index % PORT_VERTEX_CACHE_SLOTS;
        u32 bit = 1u << slot;
        u32 before = written;
        port_index_vertex(cache, state, index, vertices, base, &written, &indices[k]);
        if (written != before) {
            if (port_probe_has_wrapped_span(cache, index)) {
                ++port_packet_probe.wrapped;
            } else {
                PortDecodedVertex* latest = port_probe_lookup(now, index, 0);
                if (!latest) {
                    PortDecodedVertex* previous = continuation ? port_probe_lookup(prior, index, 0) : NULL;
                    if (previous && !memcmp(previous->source, cache->entries[slot].source, cache->source_bytes)) {
                        if ((port_packet_probe.tail_valid & ~touched & bit) && port_packet_probe.tail_indices[slot] == index)
                            retained[retained_count++] = previous;
                        else
                            other[other_count++] = previous;
                    } else if (previous) {
                        ++port_packet_probe.mutable;
                    }
                    latest = port_probe_lookup(now, index, 1);
                }
                memcpy(latest->source, cache->entries[slot].source, cache->source_bytes);
            }
        }
        touched |= bit;
    }
    /* Start of the next packet observes the last version of each index. A hit
     * that occurs again inside the current packet is not charged to its boundary. */
    port_packet_probe.tail_valid = cache->valid;
    for (unsigned slot = 0; slot < PORT_VERTEX_CACHE_SLOTS; ++slot)
        if (cache->valid & (1u << slot)) port_packet_probe.tail_indices[slot] = cache->entries[slot].index;
    port_packet_probe.references += count;
    port_packet_probe.continuations += continuation;
    port_packet_probe.cold_vertices += written;
    port_packet_probe.repeats += retained_count + other_count;
    port_packet_probe.retained += retained_count;
    port_packet_probe.retained_seconds += port_probe_decode_seconds(cache, state, retained, retained_count);
    port_packet_probe.other_seconds += port_probe_decode_seconds(cache, state, other, other_count);
    return written;
}

static int port_finish_packet_window(int clean)
{
    fprintf(stderr, "[vertex-packets] packets=%llu continued=%llu float3_refs=%llu\n",
            port_packet_stats.packets, port_packet_stats.continued, port_packet_stats.float3_refs);
    memset(&port_packet_stats, 0, sizeof(port_packet_stats));
    if (!port_sample_packet_vertices) return 0;
    const char* tag = clean ? "vertex-packet-profile" : "vertex-packet-profile-discarded";
    fprintf(stderr, "[%s] refs=%llu continued=%llu cold=%llu repeats=%llu retained=%llu "
                    "changed=%llu wrapped=%llu retained_ms=%.6f other_ms=%.6f\n",
            tag, port_packet_probe.references, port_packet_probe.continuations, port_packet_probe.cold_vertices,
            port_packet_probe.repeats, port_packet_probe.retained, port_packet_probe.mutable, port_packet_probe.wrapped,
            port_packet_probe.retained_seconds * 1000, port_packet_probe.other_seconds * 1000);
    port_sample_packet_vertices = 0;
    port_packet_stream.state = NULL;
    memset(&port_packet_probe, 0, sizeof(port_packet_probe));
    return clean;
}
