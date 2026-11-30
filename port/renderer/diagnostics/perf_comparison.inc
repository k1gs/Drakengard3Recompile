/* A comparison starts at the first complete PERF boundary after the controller
 * creates its trigger. Hold each mode for two windows and reverse each pair. */
typedef struct {
    const char* trigger;
    int window;
} PortPerfComparison;

static int port_use_local_index_base = 1;
static int port_fast_vertex_expansion = 1;
static int port_use_index_upload = 1;
static int port_use_vertex_attributes = 1;
static int port_use_packet_vertices = 1;
static int port_sample_packet_vertices;
static int port_finish_packet_window(int clean);
static int port_reuse_null_srvs = 1;
static u64 port_null_srv_requests;
static u64 port_null_srv_reused;
static int port_legacy_screen_copy;
static unsigned port_screen_copy_count;
static u64 port_screen_copy_bytes;
static u32 port_verify_index_references;
static u32 port_verify_attribute_references;
/* The verifier is bounded to the PERF period in which its trigger is armed. */
static void port_finish_vertex_attribute_verification(void);
static void port_begin_vertex_attribute_verification(void);
static struct {
    u64 expanded;
    u64 indices;
    u64 vertices;
} port_upload_stats;

static int port_next_compare_mode(PortPerfComparison* comparison, const char* label)
{
    static const int modes[] = {0, 1, 1, 0};
    if (!comparison->trigger) return -1;
    if (comparison->window < 0) {
        FILE* file = fopen(comparison->trigger, "rb");
        if (!file) return -1;
        fclose(file);
    } else {
        int window = comparison->window;
        fprintf(stderr, "[%s] window=%d mode=%d\n", label, window, modes[(window / 2) % 4]);
    }
    ++comparison->window;
    return modes[(comparison->window / 2) % 4];
}

static void port_arm_upload_verification(const char** trigger, u32* remaining)
{
    if (!*trigger) return;
    FILE* request = fopen(*trigger, "rb");
    if (!request) return;
    fclose(request);
    *remaining = 65536;
    *trigger = NULL;
}

static void port_update_perf_comparisons(void)
{
    extern void port_gcm_set_zpass_compare_mode(int enabled);
    extern void port_gcm_set_zpass_packet_mode(int enabled);
    static PortPerfComparison packets = {NULL, -1};
    static PortPerfComparison zpass = {NULL, -1}, indices = {NULL, -1}, expansion = {NULL, -1};
    static PortPerfComparison queue = {NULL, -1};
    static PortPerfComparison screen_copy = {NULL, -1};
    static PortPerfComparison null_srvs = {NULL, -1};
    static PortPerfComparison upload = {NULL, -1};
    static PortPerfComparison attributes = {NULL, -1};
    static PortPerfComparison vertices = {NULL, -1};
    static const char* sample_packets;
    static const char *verify_trigger, *attribute_verify_trigger;
    static int initialized;
    port_finish_vertex_attribute_verification();
    if (!initialized) {
        zpass.trigger = getenv("PORT_ZPASS_COMPARE_TRIGGER");
        packets.trigger = getenv("PORT_ZPASS_PACKET_COMPARE_TRIGGER");
        indices.trigger = getenv("PORT_VERTEX_COMPARE_TRIGGER");
        expansion.trigger = getenv("PORT_VERTEX_EXPAND_COMPARE_TRIGGER");
        queue.trigger = getenv("PORT_QUEUE_FENCE_COMPARE_TRIGGER");
        screen_copy.trigger = getenv("PORT_SCREEN_COPY_COMPARE_TRIGGER");
        null_srvs.trigger = getenv("PORT_NULL_SRV_COMPARE_TRIGGER");
        upload.trigger = getenv("PORT_INDEX_UPLOAD_COMPARE_TRIGGER");
        verify_trigger = getenv("PORT_INDEX_UPLOAD_VERIFY_TRIGGER");
        attributes.trigger = getenv("PORT_VERTEX_ATTRIBUTES_COMPARE_TRIGGER");
        vertices.trigger = getenv("PORT_VERTEX_PACKET_COMPARE_TRIGGER");
        sample_packets = getenv("PORT_VERTEX_PACKET_PROFILE_TRIGGER");
        attribute_verify_trigger = getenv("PORT_VERTEX_ATTRIBUTES_VERIFY_TRIGGER");
        initialized = 1;
    }
    int reports_mode = port_next_compare_mode(&zpass, "ZPASS-compare");
    if (reports_mode >= 0) port_gcm_set_zpass_compare_mode(reports_mode);
    int packet_mode = port_next_compare_mode(&packets, "ZPASS-packets");
    if (packet_mode >= 0) port_gcm_set_zpass_packet_mode(packet_mode);
    int index_mode = port_next_compare_mode(&indices, "VP-index-compare");
    if (index_mode >= 0) port_use_local_index_base = index_mode;
    int expansion_mode = port_next_compare_mode(&expansion, "VP-expand-compare");
    if (expansion_mode >= 0) port_fast_vertex_expansion = expansion_mode;
    port_emit_queue_stats();
    fprintf(stderr, "[screen-copy-work] copies=%u bytes=%llu\n",
            port_screen_copy_count, (unsigned long long)port_screen_copy_bytes);
    port_screen_copy_count = 0;
    port_screen_copy_bytes = 0;
    int screen_mode = port_next_compare_mode(&screen_copy, "screen-copy-compare");
    if (screen_mode >= 0) port_legacy_screen_copy = !screen_mode;
    fprintf(stderr, "[null-srv] requested=%llu reused=%llu written=%llu\n",
            port_null_srv_requests, port_null_srv_reused, port_null_srv_requests - port_null_srv_reused);
    port_null_srv_requests = port_null_srv_reused = 0;
    int null_mode = port_next_compare_mode(&null_srvs, "null-srv-compare");
    if (null_mode >= 0) port_reuse_null_srvs = null_mode;
    int queue_mode = port_next_compare_mode(&queue, "queue-fence-compare");
    if (queue_mode >= 0) port_reuse_queue_ticket = queue_mode;
    fprintf(stderr, "[index-upload] expanded=%llu indices=%llu vertices=%llu reused=%llu\n",
            (unsigned long long)port_upload_stats.expanded, (unsigned long long)port_upload_stats.indices,
            (unsigned long long)port_upload_stats.vertices,
            (unsigned long long)(port_upload_stats.indices - port_upload_stats.vertices));
    memset(&port_upload_stats, 0, sizeof(port_upload_stats));
    if (port_mixed_identity_indices) {
        fprintf(stderr, "[index-upload-mixed] identity=%llu\n", (unsigned long long)port_mixed_identity_indices);
        port_mixed_identity_indices = 0;
    }
    port_emit_vertex_input_usage();
    port_arm_upload_verification(&verify_trigger, &port_verify_index_references);
    if (attribute_verify_trigger) {
        FILE* request = fopen(attribute_verify_trigger, "rb");
        if (request) {
            fclose(request);
            attribute_verify_trigger = NULL;
            port_begin_vertex_attribute_verification();
        }
    }
    int upload_mode = port_next_compare_mode(&upload, "index-upload-compare");
    if (upload_mode >= 0) port_use_index_upload = upload_mode;
    int attribute_mode = port_next_compare_mode(&attributes, "vertex-attributes-compare");
    if (attribute_mode >= 0) port_use_vertex_attributes = attribute_mode;
    int clean = !port_last_window_compiled_shaders && !s_perf_pso_miss && !s_perf_fp_compiles;
    if (port_finish_packet_window(clean)) sample_packets = NULL;
    if (sample_packets) {
        FILE* request = fopen(sample_packets, "rb");
        if (request) {
            fclose(request);
            port_sample_packet_vertices = clean;
            return;
        }
    }
    int vertex_mode = port_next_compare_mode(&vertices, "vertex-packet-compare");
    if (vertex_mode >= 0) port_use_packet_vertices = vertex_mode;
}
