#include "ARAParameterBridge.h"
#include "ARAIntegration.h"
#include "PluginProcessor.h"
#include <algorithm>
#include <cmath>

namespace
{
// Created, queried, and destroyed on the ARA control/message thread only.
std::vector<Mode3ARAParameterBridge*>& bridges()
{
    static std::vector<Mode3ARAParameterBridge*> result;
    return result;
}

bool isControlThread()
{
    auto* manager = juce::MessageManager::getInstanceWithoutCreating();
    return manager != nullptr && manager->isThisTheMessageThread();
}
}

Mode3ARAParameterBridge::Mode3ARAParameterBridge(Mode3AudioProcessor& owner) : processor(owner)
{
    for (auto* parameter : processor.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);
        if (ranged == nullptr)
            continue;
        auto binding = std::make_unique<Binding>();
        binding->id = ranged->getParameterID();
        binding->value = processor.parameters.getRawParameterValue(binding->id);
        initialNeedsPublishing = initialNeedsPublishing
            || std::abs(binding->value->load()
                - ranged->convertFrom0to1(ranged->getDefaultValue())) > 1.0e-6f;
        processor.parameters.addParameterListener(binding->id, this);
        bindings.push_back(std::move(binding));
    }
    initialState = Mode3ARAParameterState::fromValueTree(currentParameterState());
    if (auto* view = processor.getEditorView())
        view->addListener(this);
    bridges().push_back(this);
    startTimerHz(60);
}

Mode3ARAParameterBridge::~Mode3ARAParameterBridge()
{
    stopTimer();
    if (auto* view = processor.getEditorView())
        view->removeListener(this);
    auto& all = bridges();
    all.erase(std::remove(all.begin(), all.end(), this), all.end());
    for (const auto& binding : bindings)
        processor.parameters.removeParameterListener(binding->id, this);
}

ARA::PlugIn::DocumentController* Mode3ARAParameterBridge::getDocumentController() const noexcept
{
    return processor.getDocumentController();
}

void Mode3ARAParameterBridge::parameterChanged(const juce::String& id, float value)
{
    if (isControlThread() && applyingState.load(std::memory_order_relaxed))
        return;
    // GUI gestures already run on the ARA control thread. Publish their delta
    // immediately, before a selection change or closing the editor can retarget
    // it. Do not replace the APVTS here while its listener is still running.
    if (isControlThread() && !synchronising)
    {
        const auto targets = getTargets();
        if (!targets.empty())
        {
            applyChanges({{id, value}}, targets);
            return;
        }
    }
    for (const auto& binding : bindings)
        if (binding->id == id)
        {
            binding->dirty.store(true, std::memory_order_release);
            break;
        }
}

std::vector<juce::ARAAudioModification*> Mode3ARAParameterBridge::getTargets() const
{
    std::vector<juce::ARAAudioModification*> result;
    auto* document = getDocumentController();
    if (document == nullptr || document->getDocument() == nullptr)
        return result;
    const auto add = [&result](juce::ARAPlaybackRegion* region)
    {
        auto* modification = region->getAudioModification();
        if (std::find(result.begin(), result.end(), modification) == result.end())
            result.push_back(modification);
    };

    // Explicit renderer assignments belong to this plug-in's track, unlike
    // the document-wide editor selection. Always prefer these assignments.
    if (auto* renderer = processor.getEditorRenderer())
    {
        for (auto* region : renderer->getPlaybackRegions())
            add(region);
        for (auto* sequence : renderer->getRegionSequences())
            for (auto* region : sequence->getPlaybackRegions<juce::ARAPlaybackRegion>())
                add(region);
    }
    if (result.empty())
        if (auto* renderer = processor.getPlaybackRenderer())
            for (auto* region : renderer->getPlaybackRegions())
                add(region);
    if (!result.empty())
        return result;

    // Hosts only maintain selection and visibility while the view is open.
    // Never guess by applying edits to every region in a shared document.
    if (editorOpen)
        if (auto* view = processor.getEditorView())
        {
            const auto& hidden = view->getHiddenRegionSequences();
            for (auto* region : view->getViewSelection().getEffectivePlaybackRegions<juce::ARAPlaybackRegion>())
                if (std::find(hidden.begin(), hidden.end(), region->getRegionSequence()) == hidden.end())
                    add(region);
        }
    return result;
}

juce::ValueTree Mode3ARAParameterBridge::currentParameterState() const
{
    juce::ValueTree state("Mode3State");
    for (const auto& binding : bindings)
    {
        juce::ValueTree parameter("PARAM");
        parameter.setProperty("id", binding->id, nullptr);
        parameter.setProperty("value", binding->value->load(), nullptr);
        state.addChild(parameter, -1, nullptr);
    }
    return state;
}

void Mode3ARAParameterBridge::adopt(const std::shared_ptr<const Mode3ARAParameterState>& state)
{
    if (state == nullptr || state == observedState)
        return;
    applyingState.store(true, std::memory_order_relaxed);
    processor.parameters.replaceState(state->parameters.createCopy());
    applyingState.store(false, std::memory_order_relaxed);
    observedState = state;
}

void Mode3ARAParameterBridge::applyChanges(
    const std::vector<std::pair<juce::String, float>>& changes,
    const std::vector<juce::ARAAudioModification*>& targets)
{
    for (auto* target : targets)
    {
        const auto stored = getMode3ARAParameters(*target);
        // An untouched selection starts from the initial AU state, never the
        // sound of whichever unrelated region was previously visible.
        auto state = (stored != nullptr ? stored : initialState)->parameters.createCopy();
        for (const auto& change : changes)
        {
            auto parameter = state.getChildWithProperty("id", change.first);
            if (parameter.isValid())
                parameter.setProperty("value", change.second, nullptr);
        }
        setMode3ARAParameters(*target, Mode3ARAParameterState::fromValueTree(state));
    }
    // The APVTS already contains this bridge's edits. Mirroring our own
    // snapshot back could erase a newer audio-thread change made while we
    // were publishing it; leave those raw atomics and dirty flags untouched.
    if (!targets.empty())
        observedState = getMode3ARAParameters(*targets.front());
}

void Mode3ARAParameterBridge::synchronise()
{
    if (!isControlThread() || synchronising)
        return;
    const juce::ScopedValueSetter<bool> guard(synchronising, true);
    const auto targets = getTargets();
    if (targets.empty())
        return;

    // Older sessions only persisted AU state. Seed an uninitialised ARA
    // modification from that state, while letting restored ARA data win.
    if (initialNeedsPublishing)
    {
        for (auto* target : targets)
            if (getMode3ARAParameters(*target) == nullptr)
                setMode3ARAParameters(*target, initialState);
        initialNeedsPublishing = false;
    }

    std::vector<std::pair<juce::String, float>> changes;
    for (const auto& binding : bindings)
        if (binding->dirty.exchange(false, std::memory_order_acq_rel))
            changes.emplace_back(binding->id, binding->value->load());

    if (!changes.empty())
        applyChanges(changes, targets);
    const auto stored = getMode3ARAParameters(*targets.front());
    adopt(stored != nullptr ? stored : initialState);
}

void Mode3ARAParameterBridge::setEditorOpen(bool open)
{
    if (!open)
        synchronise();
    editorOpen = open;
    if (open)
        synchronise();
}

std::shared_ptr<const mode3::Clip> Mode3ARAParameterBridge::getDisplayClip() const
{
    const auto targets = getTargets();
    return targets.empty() ? nullptr : getMode3ARADisplayClip(*targets.front());
}

void flushMode3ARAParameterChanges(ARA::PlugIn::DocumentController* document)
{
    if (!isControlThread())
        return;
    for (auto* bridge : bridges())
        if (bridge->getDocumentController() == document)
            bridge->synchronise();
}
