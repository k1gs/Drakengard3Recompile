/* A comparison starts at the first complete PERF boundary after the controller
 * creates its trigger. Hold each mode for two windows and reverse each pair. */
typedef struct {
    const char* trigger;
    int window;
} PortPerfComparison;

static int port_use_local_index_base = 1;
static int port_fast_vertex_expansion = 1;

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

static void port_update_perf_comparisons(void)
{
    extern void port_gcm_set_zpass_compare_mode(int enabled);
    static PortPerfComparison zpass = {NULL, -1}, indices = {NULL, -1}, expansion = {NULL, -1};
    static PortPerfComparison queue = {NULL, -1};
    static int initialized;
    if (!initialized) {
        zpass.trigger = getenv("PORT_ZPASS_COMPARE_TRIGGER");
        indices.trigger = getenv("PORT_VERTEX_COMPARE_TRIGGER");
        expansion.trigger = getenv("PORT_VERTEX_EXPAND_COMPARE_TRIGGER");
        queue.trigger = getenv("PORT_QUEUE_FENCE_COMPARE_TRIGGER");
        initialized = 1;
    }
    int reports_mode = port_next_compare_mode(&zpass, "ZPASS-compare");
    if (reports_mode >= 0) port_gcm_set_zpass_compare_mode(reports_mode);
    int index_mode = port_next_compare_mode(&indices, "VP-index-compare");
    if (index_mode >= 0) port_use_local_index_base = index_mode;
    int expansion_mode = port_next_compare_mode(&expansion, "VP-expand-compare");
    if (expansion_mode >= 0) port_fast_vertex_expansion = expansion_mode;
    port_emit_queue_stats();
    int queue_mode = port_next_compare_mode(&queue, "queue-fence-compare");
    if (queue_mode >= 0) port_reuse_queue_ticket = queue_mode;
}
