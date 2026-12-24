#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <limits>
#include <locale>
#include <memory>
#include <string>
#include <vector>

import node_base;
import processor_graph;
import fuzz;
import primitives;
import delay;
import audio_input_node;

namespace {

NodeBase* factory(const std::string& type, ProcessorGraph& graph, void*)
{
    if (type == "Fuzz") return new Fuzz(graph, 1);
    if (type == "Gain") return new Gain(graph, 1);
    if (type == "Biquad") return new Biquad(graph, 1, 44100);
    if (type == "Delay") return new Delay(graph, 1, 44100);
    if (type == "AudioInput") return new AudioInputNode(graph, 1);
    return nullptr;
}

void destroy(NodeBase* node, void*) { delete node; }

bool hasEdge(const std::string& json, const std::string& edge)
{
    return json.find(edge) != std::string::npos;
}

} // namespace

TEST_CASE("connect records an edge between registered nodes", "[registry]")
{
    ProcessorGraph graph(1);
    Fuzz a(graph, 1);
    Gain b(graph, 1);
    int ia = graph.registerNode("Fuzz", &a);
    int ib = graph.registerNode("Gain", &b);
    REQUIRE(ia != ib);

    graph.connect(&a, &b);
    graph.connectToOutput(&b);

    std::string json = graph.serializeToJson();
    REQUIRE(hasEdge(json, "\"from\": " + std::to_string(ia) + ", \"to\": " + std::to_string(ib)));
    REQUIRE(hasEdge(json, "\"from\": " + std::to_string(ib) + ", \"to\": \"output\""));
}

TEST_CASE("a new edge from a node replaces its old one", "[registry]")
{
    ProcessorGraph graph(1);
    Fuzz a(graph, 1);
    Gain b(graph, 1), c(graph, 1);
    int ia = graph.registerNode("Fuzz", &a);
    int ib = graph.registerNode("Gain", &b);
    int ic = graph.registerNode("Gain", &c);

    graph.connect(&a, &b);
    graph.connect(&a, &c);

    std::string json = graph.serializeToJson();
    REQUIRE_FALSE(hasEdge(json, "\"from\": " + std::to_string(ia) + ", \"to\": " + std::to_string(ib)));
    REQUIRE(hasEdge(json, "\"from\": " + std::to_string(ia) + ", \"to\": " + std::to_string(ic)));
}

TEST_CASE("edges to unregistered nodes are not recorded", "[registry]")
{
    ProcessorGraph graph(1);
    Fuzz a(graph, 1);
    Gain b(graph, 1);
    graph.registerNode("Fuzz", &a);

    graph.connect(&a, &b);
    REQUIRE_FALSE(hasEdge(graph.serializeToJson(), "\"from\""));
}

TEST_CASE("postDisconnect and postRemove drop registry entries", "[registry]")
{
    ProcessorGraph graph(1);
    Fuzz a(graph, 1);
    Gain b(graph, 1);
    graph.registerNode("Fuzz", &a);
    graph.registerNode("Gain", &b);
    REQUIRE(graph.postConnect(&a, &b));
    REQUIRE(hasEdge(graph.serializeToJson(), "\"from\""));

    REQUIRE(graph.postDisconnect(&a));
    REQUIRE_FALSE(hasEdge(graph.serializeToJson(), "\"from\""));

    REQUIRE(graph.postRemove(&b));
    REQUIRE(graph.findNodeId(&b) == -1);
    REQUIRE(graph.getRegisteredNodes().size() == 1);

    float buf[8];
    graph.read(buf, 8);
    NodeBase* collected = nullptr;
    graph.collectGarbage([&](NodeBase* n) { collected = n; });
    REQUIRE(collected == &b);
}

TEST_CASE("destroying a registered node unregisters it", "[registry]")
{
    ProcessorGraph graph(1);
    auto a = std::make_unique<Fuzz>(graph, 1);
    graph.registerNode("Fuzz", a.get());
    REQUIRE(graph.getRegisteredNodes().size() == 1);

    a.reset();
    REQUIRE(graph.getRegisteredNodes().empty());
}

TEST_CASE("a node may outlive its graph", "[registry]")
{
    auto graph = std::make_unique<ProcessorGraph>(1);
    auto a = std::make_unique<Fuzz>(*graph, 1);
    graph->registerNode("Fuzz", a.get());

    graph.reset();
    a.reset(); // must not call back into the freed graph
}

TEST_CASE("preset round-trips nodes, params, edges and biquad mode", "[preset]")
{
    ProcessorGraph src(1);
    Fuzz fuzz(src, 1, 7.0f, 0.4f);
    Biquad bq(src, 1, 44100, Biquad::Mode::HighShelf, 3000.0f, 1.2f, 4.5f);
    src.registerNode("Fuzz", &fuzz);
    src.registerNode("Biquad", &bq);
    src.connect(&fuzz, &bq);
    src.connectToOutput(&bq);
    std::string json = src.serializeToJson();

    ProcessorGraph dst(1);
    REQUIRE(dst.loadFromJson(json, factory, destroy));

    const auto& nodes = dst.getRegisteredNodes();
    REQUIRE(nodes.size() == 2);
    REQUIRE(nodes[0].typeName == "Fuzz");
    REQUIRE(nodes[0].node->getParameterValue(0) == Catch::Approx(7.0f));
    REQUIRE(nodes[1].typeName == "Biquad");
    REQUIRE(nodes[1].node->getParameterValue(0) == Catch::Approx(3000.0f));
    REQUIRE(nodes[1].node->getParameterValue(3) == Catch::Approx(static_cast<float>(Biquad::Mode::HighShelf)));
    REQUIRE(dst.serializeToJson() == json);

    for (const auto& rn : dst.getRegisteredNodes()) destroy(rn.node, nullptr);
}

TEST_CASE("loading a preset replaces registered nodes and leaves others alone", "[preset]")
{
    ProcessorGraph graph(1);
    Gain host(graph, 1);
    auto* old = new Fuzz(graph, 1);
    graph.registerNode("Fuzz", old);
    graph.connect(&host, old);

    int destroyed = 0;
    auto counting = [](NodeBase* n, void* user) { ++*static_cast<int*>(user); delete n; };
    REQUIRE(graph.loadFromJson(R"({"nodes":[{"id":5,"type":"Gain"}],"connections":[]})",
                               factory, counting, &destroyed));

    REQUIRE(destroyed == 1);
    REQUIRE(graph.getRegisteredNodes().size() == 1);
    REQUIRE(graph.getRegisteredNodes()[0].id == 5);
    REQUIRE(graph.findNodeId(&host) == -1);

    delete graph.getRegisteredNodes()[0].node;
}

TEST_CASE("loading fails without side effects on unknown type or pending commands", "[preset]")
{
    ProcessorGraph graph(1);
    auto* keep = new Fuzz(graph, 1);
    graph.registerNode("Fuzz", keep);

    REQUIRE_FALSE(graph.loadFromJson(R"({"nodes":[{"id":1,"type":"Nope"}],"connections":[]})",
                                     factory, destroy));
    REQUIRE(graph.getRegisteredNodes().size() == 1);
    REQUIRE(graph.getRegisteredNodes()[0].node == keep);

    Gain other(graph, 1);
    REQUIRE(graph.postConnect(keep, &other));
    REQUIRE(graph.hasPendingCommands());
    REQUIRE_FALSE(graph.loadFromJson(R"({"nodes":[],"connections":[]})", factory, destroy));
    REQUIRE(graph.getRegisteredNodes().size() == 1);

    float buf[8];
    graph.read(buf, 8);
    REQUIRE_FALSE(graph.hasPendingCommands());
    delete keep;
}

TEST_CASE("impossible edges are rejected and not recorded", "[registry]")
{
    ProcessorGraph graph(2);
    Gain mono(graph, 1), stereo(graph, 2), next(graph, 2);
    AudioInputNode source(graph, 2);
    graph.registerNode("Gain", &mono);
    graph.registerNode("Gain", &stereo);
    graph.registerNode("Gain", &next);
    graph.registerNode("AudioInput", &source);
    graph.connect(&stereo, &next);
    std::string before = graph.serializeToJson();

    REQUIRE_THROWS(graph.connect(&mono, &stereo));
    REQUIRE_THROWS(graph.connect(&stereo, &stereo));
    REQUIRE_THROWS(graph.connect(&stereo, &source));
    REQUIRE_THROWS(graph.connectToOutput(&mono));
    REQUIRE_THROWS(graph.postConnect(&stereo, &mono));
    REQUIRE_THROWS(graph.postConnectToOutput(&mono));
    REQUIRE_FALSE(graph.hasPendingCommands());
    REQUIRE(graph.serializeToJson() == before);
}

TEST_CASE("every accepted removal is collected", "[registry]")
{
    ProcessorGraph graph(1);
    std::vector<std::unique_ptr<Gain>> nodes;
    int accepted = 0, collected = 0;
    float buf[8];

    for (int i = 0; i < 100; ++i)
    {
        nodes.push_back(std::make_unique<Gain>(graph, 1));
        if (graph.postRemove(nodes.back().get())) ++accepted;
        graph.read(buf, 8);
    }
    graph.collectGarbage([&](NodeBase*) { ++collected; });
    REQUIRE(accepted == 63);
    REQUIRE(collected == accepted);

    REQUIRE(graph.postRemove(nodes[99].get())); // room again
    REQUIRE(graph.collectOne() == nullptr);     // not applied yet
    graph.read(buf, 8);
    REQUIRE(graph.collectOne() == nodes[99].get());
}

TEST_CASE("a preset cut short is rejected without side effects", "[preset]")
{
    ProcessorGraph graph(1);
    Fuzz fuzz(graph, 1);
    Gain gain(graph, 1);
    graph.registerNode("Fuzz", &fuzz);
    graph.registerNode("Gain", &gain);
    graph.connect(&fuzz, &gain);
    graph.connectToOutput(&gain);

    std::string json = graph.serializeToJson();
    for (std::size_t len = 0; len < json.size(); ++len)
        REQUIRE_FALSE(graph.loadFromJson(json.substr(0, len), factory, destroy));
    REQUIRE(graph.serializeToJson() == json);
}

TEST_CASE("a preset with an impossible edge is rejected", "[preset]")
{
    ProcessorGraph graph(1);
    Fuzz keep(graph, 1);
    graph.registerNode("Fuzz", &keep);
    REQUIRE_FALSE(graph.loadFromJson(
        R"({"nodes":[{"id":1,"type":"Gain"}],"connections":[{"from":1,"to":1}]})", factory, destroy));
    REQUIRE(graph.findNodeId(&keep) != -1);
}

TEST_CASE("presets keep exact values in any locale", "[preset]")
{
    struct Comma : std::numpunct<char>
    {
        char do_decimal_point() const override { return ','; }
        char do_thousands_sep() const override { return '.'; }
        std::string do_grouping() const override { return "\\3"; }
    };
    struct Restore
    {
        std::locale old = std::locale::global(std::locale(std::locale::classic(), new Comma));
        ~Restore() { std::locale::global(old); }
    } restore;

    ProcessorGraph src(1);
    Biquad bq(src, 1, 44100, Biquad::Mode::LowPass, 12345.678f, 0.1f);
    Delay delay(src, 1, 44100, 0.3f);
    src.registerNode(12345, "Biquad", &bq);
    src.registerNode("Delay", &delay);
    bq.setDbGain(std::numeric_limits<float>::infinity()); // saved as the default

    ProcessorGraph dst(1);
    REQUIRE(dst.loadFromJson(src.serializeToJson(), factory, destroy));
    const auto nodes = dst.getRegisteredNodes();
    REQUIRE(nodes[0].id == 12345);
    REQUIRE(nodes[0].node->getParameterValue(0) == 12345.678f);
    REQUIRE(nodes[0].node->getParameterValue(1) == 0.1f);
    REQUIRE(nodes[0].node->getParameterValue(2) == 0.0f);
    REQUIRE(nodes[1].node->getParameterValue(2) == 0.3f);
    for (const auto& rn : nodes) destroy(rn.node, nullptr);
}

TEST_CASE("loading a preset keeps the live audio input", "[preset]")
{
    ProcessorGraph graph(1);
    AudioInputNode input(graph, 1);
    auto* gain = new Gain(graph, 1);
    graph.registerNode("AudioInput", &input);
    graph.registerNode("Gain", gain);
    graph.connect(&input, gain);
    graph.connectToOutput(gain);
    std::string withInput = graph.serializeToJson();

    auto playsInput = [&] {
        float in[4] = {1.0f, 2.0f, 3.0f, 4.0f}, out[4] = {};
        input.writeInput(in, 4);
        graph.read(out, 4);
        input.clearInput();
        return out[0] == 1.0f && out[3] == 4.0f;
    };
    REQUIRE(playsInput());

    // reused by a preset that has an input
    REQUIRE(graph.loadFromJson(withInput, factory, destroy));
    REQUIRE(graph.serializeToJson() == withInput);
    REQUIRE(playsInput());

    // untouched by a load that fails late
    REQUIRE_FALSE(graph.loadFromJson(
        R"({"nodes":[{"id":9,"type":"AudioInput"},{"id":10,"type":"Nope"}],"connections":[]})",
        factory, destroy));
    REQUIRE(playsInput());

    // kept, but silent, for a preset without one, then picked up again
    REQUIRE(graph.loadFromJson(R"({"nodes":[{"id":1,"type":"Gain"}],"connections":[]})", factory, destroy));
    REQUIRE(graph.findNodeId(&input) != -1);
    REQUIRE_FALSE(playsInput());
    REQUIRE(graph.loadFromJson(withInput, factory, destroy));
    REQUIRE(playsInput());

    const auto nodes = graph.getRegisteredNodes();
    for (const auto& rn : nodes)
        if (rn.node != &input) destroy(rn.node, nullptr);
}

TEST_CASE("the registry can not be left with a dangling node", "[registry]")
{
    ProcessorGraph graph(1);
    auto gain = std::make_unique<Gain>(graph, 1);
    Gain other(graph, 1);
    int id = graph.registerNode("Gain", gain.get());

    REQUIRE_THROWS(graph.registerNode("Again", gain.get()));
    REQUIRE_THROWS(graph.registerNode(id, "Gain", &other));
    REQUIRE_THROWS(graph.registerNode(-5, "Gain", &other));
    REQUIRE_THROWS(graph.registerNode(std::numeric_limits<int>::max(), "Gain", &other));

    gain.reset();
    REQUIRE(graph.getRegisteredNodes().empty());
    REQUIRE(graph.registerNode("Gain", &other) == id + 1);
}

TEST_CASE("an edge to an unregistered node replaces the recorded one", "[registry]")
{
    ProcessorGraph graph(1);
    Gain a(graph, 1), hidden(graph, 1);
    graph.registerNode("Gain", &a);
    graph.connectToOutput(&a);
    REQUIRE(hasEdge(graph.serializeToJson(), "\"output\""));
    graph.connect(&a, &hidden);
    REQUIRE_FALSE(hasEdge(graph.serializeToJson(), "\"from\""));
}

TEST_CASE("malformed presets are rejected", "[preset]")
{
    ProcessorGraph graph(1);
    Gain keep(graph, 1);
    graph.registerNode("Gain", &keep);

    auto preset = [](const std::string& nodes, const std::string& connections) {
        return "{\"nodes\":[" + nodes + "],\"connections\":[" + connections + "]}";
    };
    const std::string gain = R"({"id":0,"type":"Gain"},{"id":1,"type":"Gain"})";
    for (const std::string& bad : {
             std::string("{}"), std::string(R"({"nodes":[]})"), std::string(R"({"connections":[]})"),
             preset(R"({"id":-1,"type":"Gain"})", ""),
             preset(R"({"id":2147483647,"type":"Gain"})", ""),
             preset(R"({"id":99999999999,"type":"Gain"})", ""),
             preset(R"({"id":1,"type":"Gain"},{"id":1,"type":"Fuzz"})", ""),
             preset(R"({"type":"Gain"},{"type":"Fuzz"})", ""),
             preset(R"({"id":1,"type":"Gain","params":{"gain":"0.8"}})", ""),
             preset(R"({"id":1,"type":"Gain","params":{"gain":}})", ""),
             preset(R"({"id":1,"type":"Gain","extra":})", ""),
             preset(R"({"id":1,"type":"Gain","extra":[1})", ""),
             preset(gain, R"({"from":1,"to":"Output"})"),
             preset(gain, R"({"from":1,"to":1e30})"),
             preset(gain, R"({"from":1,"to":7})")})
    {
        INFO(bad);
        REQUIRE_FALSE(graph.loadFromJson(bad, factory, destroy));
        REQUIRE(graph.findNodeId(&keep) != -1);
    }
}

TEST_CASE("presets may have fields this version does not know", "[preset]")
{
    ProcessorGraph graph(1);
    REQUIRE(graph.loadFromJson(R"({"version": 2, "meta": {"tags": ["a}", "b\"]"], "x": [[1], {}]},
        "nodes": [{"name": "boost", "id": 16777217, "type": "Gain", "ui": {"x": 1.5e3}, "on": true},
                  {"id": 16777216, "type": "Fuzz"}],
        "connections": [{"colour": null, "from": 16777216, "to": 16777217}], "last": "z"})", factory, destroy));
    REQUIRE(hasEdge(graph.serializeToJson(), "\"from\": 16777216, \"to\": 16777217"));
    const auto nodes = graph.getRegisteredNodes();
    for (const auto& rn : nodes) destroy(rn.node, nullptr);
}

TEST_CASE("values outside a slider's range survive a preset", "[preset]")
{
    ProcessorGraph graph(1);
    auto* inverter = new Gain(graph, 1, -1.0f); // swaps the phase
    graph.registerNode("Gain", inverter);
    REQUIRE(graph.loadFromJson(graph.serializeToJson(), factory, destroy));
    NodeBase* loaded = graph.getRegisteredNodes()[0].node;
    REQUIRE(loaded->getParameterValue(0) == -1.0f);
    destroy(loaded, nullptr);
}
