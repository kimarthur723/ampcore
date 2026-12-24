module;
#include "miniaudio.h"
#include <stdexcept>
#include <string>
#include <vector>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#if defined(__SSE2__) || defined(_M_X64)
#include <xmmintrin.h>
#define AMPCORE_FLUSH_DENORMALS_X86
#endif

export module processor_graph;

import node_base;
import preset;

// lock-free single-producer single-consumer ring buffer
// N must be a power of 2
template<typename T, size_t N>
class SPSCQueue
{
    static_assert((N & (N - 1)) == 0, "N must be a power of 2");

    T buffer_[N];
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};

public:
    static constexpr size_t capacity = N - 1;

    bool push(const T& val)
    {
        size_t tail = tail_.load(std::memory_order_relaxed);
        size_t next = (tail + 1) & (N - 1);

        if (next == head_.load(std::memory_order_acquire))
            return false; // full

        buffer_[tail] = val;
        tail_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(T& val)
    {
        size_t head = head_.load(std::memory_order_relaxed);

        if (head == tail_.load(std::memory_order_acquire))
            return false; // empty

        val = buffer_[head];
        head_.store((head + 1) & (N - 1), std::memory_order_release);
        return true;
    }

    // like pop, but the slot counts as occupied until fn has returned
    template<typename Fn>
    bool consume(Fn&& fn)
    {
        size_t head = head_.load(std::memory_order_relaxed);

        if (head == tail_.load(std::memory_order_acquire))
            return false; // empty

        fn(buffer_[head]);
        head_.store((head + 1) & (N - 1), std::memory_order_release);
        return true;
    }

    bool empty() const
    {
        return head_.load(std::memory_order_acquire) == tail_.load(std::memory_order_acquire);
    }
};

struct GraphCommand
{
    enum class Type : uint8_t { Connect, ConnectToOutput, Disconnect, Remove };
    Type type;
    NodeBase* a;
    NodeBase* b; // null for ConnectToOutput and Remove
};

// Decaying tails end in denormals, which are up to 100x slower to compute with.
// miniaudio flushes them to zero in the device callback; this covers offline
// reads too, and restores the caller's mode afterwards.
class DenormalGuard
{
public:
#if defined(AMPCORE_FLUSH_DENORMALS_X86)
    DenormalGuard() : saved_(_mm_getcsr()) { _mm_setcsr(saved_ | 0x8040); }
    ~DenormalGuard() { _mm_setcsr(saved_); }
private:
    unsigned saved_;
#elif defined(__aarch64__) && defined(__GNUC__)
    DenormalGuard()
    {
        __asm__ volatile("mrs %0, fpcr" : "=r"(saved_));
        __asm__ volatile("msr fpcr, %0" : : "r"(saved_ | (1ull << 24)));
    }
    ~DenormalGuard() { __asm__ volatile("msr fpcr, %0" : : "r"(saved_)); }
private:
    unsigned long long saved_;
#else
    DenormalGuard() {}
#endif
};

export class ProcessorGraph
{
public:
    ProcessorGraph(ma_uint32 channels);

    ~ProcessorGraph();

    // pinned: ma_node_graph points into itself and every node points at it
    ProcessorGraph(const ProcessorGraph&) = delete;
    ProcessorGraph& operator=(const ProcessorGraph&) = delete;

    ma_node_graph* get();
    ma_node* getEndpoint();
    ma_uint32 getChannels() const;

    // drains command queue then reads; called by audio thread
    ma_uint32 read(float* output, ma_uint32 frameCount);

    // All four connect calls throw std::invalid_argument for an edge that can't
    // exist: different channel counts, a node into itself, or into a source.

    // immediate — safe to call before engine starts
    void connect(NodeBase* from, NodeBase* to);
    void connectToOutput(NodeBase* node);

    // thread-safe — enqueue mutations for the audio thread to apply; false if
    // the queue is full. A node named here must stay alive until the audio
    // thread has applied the command: postRemove it and wait for collectGarbage.
    bool postConnect(NodeBase* from, NodeBase* to);
    bool postConnectToOutput(NodeBase* node);
    bool postDisconnect(NodeBase* node); // detaches node without destroying it
    bool postRemove(NodeBase* node);    // also false if too many removed nodes are uncollected

    // node registry — registered nodes are serialized; connections between them
    // are recorded by connect/post* and dropped by postDisconnect/postRemove
    struct RegisteredNode {
        int id;
        std::string typeName;
        NodeBase* node;
    };

    // Throws std::invalid_argument if the node is registered already, or the id
    // is taken, negative or INT_MAX.
    int  registerNode(const std::string& typeName, NodeBase* node);
    void registerNode(int id, const std::string& typeName, NodeBase* node);
    void unregisterNode(int id);
    void unregisterNode(NodeBase* node);
    int  findNodeId(const NodeBase* node) const;
    const std::vector<RegisteredNode>& getRegisteredNodes() const { return registeredNodes_; }

    void registerConnection(int fromId, int toId, bool toOutput = false);

    bool hasPendingCommands() const { return !commandQueue_.empty(); }

    // serialization
    using CreateNodeFn  = NodeBase* (*)(const std::string& type, ProcessorGraph& graph, void* user);
    using DestroyNodeFn = void (*)(NodeBase* node, void* user);

    std::string serializeToJson() const;

    // replaces registered nodes only; fails without side effects on bad json
    // or pending commands. An existing "AudioInput" node is kept and reused,
    // because the engine holds a pointer to it; with several, the first one
    // registered. detach blocks until the audio
    // thread is done with the node, so this is live-safe but stalls the caller
    // briefly
    bool loadFromJson(const std::string& json,
                      CreateNodeFn createNode,
                      DestroyNodeFn destroyNode,
                      void* user = nullptr);

    // call from GUI thread to reclaim nodes removed via postRemove
    NodeBase* collectOne() // nullptr if there are none
    {
        NodeBase* node = nullptr;
        if (gcQueue_.pop(node)) --uncollected_;
        return node;
    }

    template<typename Fn>
    void collectGarbage(Fn&& fn)
    {
        while (NodeBase* node = collectOne())
            fn(node);
    }

private:
    std::vector<RegisteredNode> registeredNodes_;
    int nextNodeId_ = 1;

    struct RegisteredConnection {
        int fromId;
        int toId;       // -1 means output
        bool toOutput;
    };
    std::vector<RegisteredConnection> registeredConnections_;
    ma_node_graph graph_;
    ma_uint32 channels_;
    bool initialized_;

    SPSCQueue<GraphCommand, 64> commandQueue_; // GUI -> audio
    SPSCQueue<NodeBase*, 64>    gcQueue_;      // audio -> GUI
    size_t uncollected_ = 0; // removed but not collected; GUI thread only

    void drainCommands();
    static bool canConnect(NodeBase* from, ma_node* to);
    static void requireConnectable(NodeBase* from, ma_node* to);
    void recordConnection(NodeBase* from, NodeBase* to, bool toOutput);
    void dropConnectionsFrom(NodeBase* node);
    static void onNodeDestroyed(void* ctx, NodeBase* node);
};

ProcessorGraph::ProcessorGraph(ma_uint32 channels)
    : channels_(channels), initialized_(false)
{
    requireValidChannels(channels);

    ma_node_graph_config config = ma_node_graph_config_init(channels);

    ma_result result = ma_node_graph_init(&config, nullptr, &graph_);

    if (result != MA_SUCCESS)
    {
        throw std::runtime_error(std::string("Failed to initialize graph: ") + ma_result_description(result));
    }

    initialized_ = true;
}

ProcessorGraph::~ProcessorGraph()
{
    // nodes may outlive the graph; their destructors must not call back into it
    for (auto& rn : registeredNodes_)
        rn.node->setDestroyHook(nullptr, nullptr);

    if (initialized_)
    {
        ma_node_graph_uninit(&graph_, nullptr);
    }
}

ma_node_graph* ProcessorGraph::get()
{
    return &graph_;
}

ma_node* ProcessorGraph::getEndpoint()
{
    return ma_node_graph_get_endpoint(&graph_);
}

ma_uint32 ProcessorGraph::getChannels() const
{
    return channels_;
}

void ProcessorGraph::drainCommands()
{
    // a command leaves the queue only once applied, so hasPendingCommands()
    // stays true while its nodes are in use
    auto apply = [this](const GraphCommand& cmd)
    {
        switch (cmd.type)
        {
            case GraphCommand::Type::Connect:
                ma_node_attach_output_bus(cmd.a->getNode(), 0, cmd.b->getNode(), 0);
                break;

            case GraphCommand::Type::ConnectToOutput:
                ma_node_attach_output_bus(cmd.a->getNode(), 0, ma_node_graph_get_endpoint(&graph_), 0);
                break;

            case GraphCommand::Type::Disconnect:
                ma_node_detach_output_bus(cmd.a->getNode(), 0);
                break;

            case GraphCommand::Type::Remove:
                ma_node_detach_output_bus(cmd.a->getNode(), 0);
                gcQueue_.push(cmd.a); // has room, see postRemove
                break;
        }
    };
    while (commandQueue_.consume(apply)) {}
}

bool ProcessorGraph::canConnect(NodeBase* from, ma_node* to)
{
    ma_node* node = from->getNode();
    return node != to &&
           ma_node_get_output_bus_count(node) > 0 &&
           ma_node_get_input_bus_count(to) > 0 &&
           ma_node_get_output_channels(node, 0) == ma_node_get_input_channels(to, 0);
}

void ProcessorGraph::requireConnectable(NodeBase* from, ma_node* to)
{
    if (!canConnect(from, to))
        throw std::invalid_argument(
            "Can't connect these nodes: channel counts differ, or the target takes no input");
}

ma_uint32 ProcessorGraph::read(float* output, ma_uint32 frameCount)
{
    DenormalGuard denormals;
    drainCommands();

    ma_uint64 framesRead = 0;
    ma_node_graph_read_pcm_frames(&graph_, output, frameCount, &framesRead);

    return static_cast<ma_uint32>(framesRead);
}

void ProcessorGraph::connect(NodeBase* from, NodeBase* to)
{
    requireConnectable(from, to->getNode());
    ma_node_attach_output_bus(from->getNode(), 0, to->getNode(), 0);
    recordConnection(from, to, false);
}

void ProcessorGraph::connectToOutput(NodeBase* node)
{
    requireConnectable(node, getEndpoint());
    ma_node_attach_output_bus(node->getNode(), 0, getEndpoint(), 0);
    recordConnection(node, nullptr, true);
}

bool ProcessorGraph::postConnect(NodeBase* from, NodeBase* to)
{
    requireConnectable(from, to->getNode());
    if (!commandQueue_.push({ GraphCommand::Type::Connect, from, to }))
        return false;
    recordConnection(from, to, false);
    return true;
}

bool ProcessorGraph::postConnectToOutput(NodeBase* node)
{
    requireConnectable(node, getEndpoint());
    if (!commandQueue_.push({ GraphCommand::Type::ConnectToOutput, node, nullptr }))
        return false;
    recordConnection(node, nullptr, true);
    return true;
}

bool ProcessorGraph::postDisconnect(NodeBase* node)
{
    if (!commandQueue_.push({ GraphCommand::Type::Disconnect, node, nullptr }))
        return false;
    dropConnectionsFrom(node);
    return true;
}

bool ProcessorGraph::postRemove(NodeBase* node)
{
    // the audio thread can't wait for room in the gc queue, so make sure of it here
    if (uncollected_ == decltype(gcQueue_)::capacity)
        return false;
    if (!commandQueue_.push({ GraphCommand::Type::Remove, node, nullptr }))
        return false;
    ++uncollected_;
    unregisterNode(node);
    return true;
}

// one output bus per node, so a new edge from `from` replaces the old one
void ProcessorGraph::recordConnection(NodeBase* from, NodeBase* to, bool toOutput)
{
    int fromId = findNodeId(from);
    if (fromId < 0) return;
    dropConnectionsFrom(from);

    int toId = -1;
    if (!toOutput)
    {
        toId = findNodeId(to);
        if (toId < 0) return;
    }

    registeredConnections_.push_back({fromId, toId, toOutput});
}

void ProcessorGraph::dropConnectionsFrom(NodeBase* node)
{
    int id = findNodeId(node);
    if (id < 0) return;
    std::erase_if(registeredConnections_,
                  [id](const RegisteredConnection& c) { return c.fromId == id; });
}

int ProcessorGraph::registerNode(const std::string& typeName, NodeBase* node)
{
    int id = nextNodeId_;
    registerNode(id, typeName, node);
    return id;
}

void ProcessorGraph::registerNode(int id, const std::string& typeName, NodeBase* node)
{
    if (id < 0 || id == std::numeric_limits<int>::max())
        throw std::invalid_argument("node id out of range");
    for (const auto& rn : registeredNodes_)
        if (rn.id == id || rn.node == node)
            throw std::invalid_argument("node or node id is already registered");

    registeredNodes_.push_back({id, typeName, node});
    if (id >= nextNodeId_) nextNodeId_ = id + 1;
    node->setDestroyHook(&ProcessorGraph::onNodeDestroyed, this);
}

void ProcessorGraph::unregisterNode(int id)
{
    for (auto& rn : registeredNodes_)
        if (rn.id == id) rn.node->setDestroyHook(nullptr, nullptr);
    std::erase_if(registeredNodes_,
                  [id](const RegisteredNode& rn) { return rn.id == id; });
    std::erase_if(registeredConnections_,
                  [id](const RegisteredConnection& c) { return c.fromId == id || c.toId == id; });
}

void ProcessorGraph::onNodeDestroyed(void* ctx, NodeBase* node)
{
    static_cast<ProcessorGraph*>(ctx)->unregisterNode(node);
}

void ProcessorGraph::unregisterNode(NodeBase* node)
{
    int id = findNodeId(node);
    if (id >= 0) unregisterNode(id);
}

int ProcessorGraph::findNodeId(const NodeBase* node) const
{
    for (const auto& rn : registeredNodes_)
        if (rn.node == node) return rn.id;
    return -1;
}

void ProcessorGraph::registerConnection(int fromId, int toId, bool toOutput)
{
    registeredConnections_.push_back({fromId, toId, toOutput});
}

std::string ProcessorGraph::serializeToJson() const
{
    std::vector<PresetNode> nodes;
    for (const auto& rn : registeredNodes_)
    {
        PresetNode pn;
        pn.id = rn.id;
        pn.type = rn.typeName;

        int paramCount = rn.node->getParameterCount();
        for (int i = 0; i < paramCount; ++i)
        {
            ParameterInfo info = rn.node->getParameterInfo(i);
            float val = rn.node->getParameterValue(i);
            if (!std::isfinite(val)) val = info.default_value; // not valid in json
            pn.params.push_back({info.name, val});
        }
        nodes.push_back(std::move(pn));
    }

    std::vector<PresetConnection> connections;
    for (const auto& rc : registeredConnections_)
    {
        PresetConnection pc;
        pc.from = rc.fromId;
        pc.to = rc.toId;
        pc.toOutput = rc.toOutput;
        connections.push_back(pc);
    }

    return serializePreset(nodes, connections);
}

bool ProcessorGraph::loadFromJson(const std::string& json,
                                  CreateNodeFn createNode,
                                  DestroyNodeFn destroyNode,
                                  void* user)
{
    std::vector<PresetNode> nodes;
    std::vector<PresetConnection> connections;
    if (!parsePreset(json, nodes, connections))
        return false;

    constexpr int maxId = 1 << 30; // ids of later nodes count up from the highest
    for (std::size_t i = 0; i < nodes.size(); ++i)
    {
        if (nodes[i].id < 0 || nodes[i].id > maxId) return false;
        for (std::size_t j = 0; j < i; ++j)
            if (nodes[j].id == nodes[i].id) return false;
    }

    if (hasPendingCommands())
        return false;

    // the engine writes to its input node directly; keep that node
    const std::string inputType = "AudioInput";
    NodeBase* liveInput = nullptr;
    for (const auto& rn : registeredNodes_)
        if (!liveInput && rn.typeName == inputType) liveInput = rn.node;
    bool reused = false;

    std::vector<RegisteredNode> created;
    auto destroyCreated = [&]() {
        for (auto& rn : created)
            if (rn.node != liveInput) destroyNode(rn.node, user);
    };

    for (const auto& pn : nodes)
    {
        NodeBase* node = nullptr;
        if (liveInput && !reused && pn.type == inputType)
        {
            node = liveInput;
            reused = true;
        }
        else
        {
            try { node = createNode(pn.type, *this, user); }
            catch (...) { destroyCreated(); throw; }
        }
        if (!node) { destroyCreated(); return false; }
        created.push_back({pn.id, pn.type, node});

        for (const auto& [name, value] : pn.params)
        {
            int paramCount = node->getParameterCount();
            for (int i = 0; i < paramCount; ++i)
            {
                if (node->getParameterInfo(i).name == name)
                {
                    node->setParameterValue(i, value);
                    break;
                }
            }
        }
    }

    auto lookup = [&](int id) -> NodeBase* {
        for (const auto& rn : created)
            if (rn.id == id) return rn.node;
        return nullptr;
    };
    for (const auto& pc : connections)
    {
        NodeBase* from = lookup(pc.from);
        NodeBase* to = pc.toOutput ? nullptr : lookup(pc.to);
        if (!from || (!pc.toOutput && !to) ||
            !canConnect(from, pc.toOutput ? getEndpoint() : to->getNode()))
        {
            destroyCreated();
            return false;
        }
    }

    auto old = std::move(registeredNodes_);
    registeredNodes_.clear();
    registeredConnections_.clear();
    for (auto& rn : old)
    {
        rn.node->setDestroyHook(nullptr, nullptr);
        ma_node_detach_output_bus(rn.node->getNode(), 0);
        if (rn.node != liveInput) destroyNode(rn.node, user);
    }

    for (auto& rn : created)
        registerNode(rn.id, rn.typeName, rn.node);
    if (liveInput && !reused)
        registerNode(inputType, liveInput);

    for (const auto& pc : connections)
    {
        if (pc.toOutput)
            connectToOutput(lookup(pc.from));
        else
            connect(lookup(pc.from), lookup(pc.to));
    }

    return true;
}
