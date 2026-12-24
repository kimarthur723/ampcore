#include <ampcore_capi.h>

int main(void)
{
    AmpcoreNode graph, fuzz;
    if (ampcore_graph_create(2, &graph) != AMPCORE_OK) return 1;
    if (ampcore_fuzz_create(graph, 2, 8.0f, 0.7f, &fuzz) != AMPCORE_OK) return 1;
    if (ampcore_graph_connect_to_output(graph, fuzz) != AMPCORE_OK) return 1;
    ampcore_fuzz_destroy(fuzz);
    ampcore_graph_destroy(graph);
    return 0;
}
