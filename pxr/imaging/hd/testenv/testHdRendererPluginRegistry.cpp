//
// Copyright 2026 Pixar
//
// Licensed under the terms set forth in the LICENSE.txt file available at
// https://openusd.org/license.
//
#include "pxr/pxr.h"

#include "pxr/imaging/hd/rendererPlugin.h"
#include "pxr/imaging/hd/rendererPluginRegistry.h"

#include "pxr/base/arch/systemInfo.h"
#include "pxr/base/plug/registry.h"
#include "pxr/base/tf/diagnostic.h"
#include "pxr/base/tf/errorMark.h"
#include "pxr/base/tf/token.h"
#include "pxr/base/tf/type.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE

namespace
{

std::atomic<int> _numConstructed(0);
std::atomic<int> _numDestroyed(0);

class _TestRendererPlugin : public HdRendererPlugin
{
public:
    _TestRendererPlugin() { ++_numConstructed; }
    ~_TestRendererPlugin() override { ++_numDestroyed; }

    bool IsSupported(
        const HdRendererCreateArgsSchema &rendererCreateArgs,
        std::string *reasonWhyNot = nullptr) const override
    {
        return true;
    }

    HdRenderDelegate *CreateRenderDelegate() override { return nullptr; }

    void DeleteRenderDelegate(HdRenderDelegate *renderDelegate) override { }
};

}

// Declared in testHdRendererPluginRegistry/plugInfo.json.
class TestHdRendererPluginA final : public _TestRendererPlugin { };
class TestHdRendererPluginB final : public _TestRendererPlugin { };

TF_REGISTRY_FUNCTION(TfType)
{
    HdRendererPluginRegistry::Define<TestHdRendererPluginA>();
    HdRendererPluginRegistry::Define<TestHdRendererPluginB>();
}

// HdRendererPluginRegistry can be used from several threads, for example to
// create renderers on different threads, or by Python bindings that don't
// hold the GIL.  The first use discovers the plugins, and plugin instances
// are created and destroyed with their reference counts.
static bool
TestThreadSafety()
{
    HdRendererPluginRegistry &registry =
        HdRendererPluginRegistry::GetInstance();
    const TfToken pluginIds[] = {
        TfToken("TestHdRendererPluginA"), TfToken("TestHdRendererPluginB") };

    constexpr size_t numThreads = 8;
    constexpr size_t numIterations = 5000;
    std::atomic<size_t> failures(0);
    std::atomic<size_t> ready(0);

    auto work = [&](size_t threadIndex) {
        // Start together, so that the first calls discover plugins at once.
        ++ready;
        while (ready < numThreads) {
            std::this_thread::yield();
        }
        for (size_t i = 0; i < numIterations; ++i) {
            // Other renderer plugins may be installed too.
            HfPluginDescVector descs;
            registry.GetPluginDescs(&descs);
            for (const TfToken &id : pluginIds) {
                if (std::count_if(descs.begin(), descs.end(),
                        [&id](const HfPluginDesc &desc) {
                            return desc.id == id; }) != 1) {
                    ++failures;
                }
            }

            const TfToken &id = pluginIds[(threadIndex + i) % 2];
            HdRendererPlugin *plugin = registry.GetRendererPlugin(id);
            if (!plugin || plugin->GetPluginId() != id) {
                ++failures;
            }
            registry.ReleasePlugin(plugin);
        }
    };

    std::vector<std::thread> threads;
    for (size_t i = 0; i < numThreads; ++i) {
        threads.emplace_back(work, i);
    }
    for (std::thread &thread : threads) {
        thread.join();
    }

    // Every instance was released, so each one created was destroyed once.
    std::cout << "Plugin instances created: " << _numConstructed
              << ", destroyed: " << _numDestroyed << std::endl;
    if (failures != 0 || _numConstructed == 0 ||
        _numConstructed != _numDestroyed) {
        std::cerr << failures << " failures" << std::endl;
        return false;
    }
    return true;
}

int
main()
{
    TfErrorMark mark;

    TF_AXIOM(!PlugRegistry::GetInstance().RegisterPlugins(
        ArchGetCwd() + "/plugInfo.json").empty());

    const bool success = TestThreadSafety();

    TF_VERIFY(mark.IsClean());

    if (success && mark.IsClean()) {
        std::cout << "OK" << std::endl;
        return EXIT_SUCCESS;
    } else {
        std::cout << "FAILED" << std::endl;
        return EXIT_FAILURE;
    }
}
