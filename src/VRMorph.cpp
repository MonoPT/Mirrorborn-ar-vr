#include "pch.h"
#include "VRDispatch.h"

#include <Windows.h>
#include <intrin.h>

namespace CCA::VRDispatch
{
namespace
{
// SKEE IBodyMorphInterface v4: three IPluginInterface entries, then ten morph methods.
constexpr std::size_t applySlot = 13;
using Apply = void (*)(SKEE::IPluginInterface *, RE::TESObjectREFR *, bool);
Apply originalApply{};
HMODULE obody{};

bool InModule(const void *address, HMODULE module)
{
    MEMORY_BASIC_INFORMATION region{};
    return VirtualQuery(address, &region, sizeof(region)) && region.Type == MEM_IMAGE &&
           region.AllocationBase == module;
}

__declspec(noinline) void ApplyMorphs(SKEE::IPluginInterface *self, RE::TESObjectREFR *ref, bool defer)
{
    if (!ref || !defer || ref != RE::PlayerCharacter::GetSingleton() ||
        !InModule(_ReturnAddress(), obody) || !OwnsTaskLock())
        return originalApply(self, ref, defer);

    // OBody already set the sliders. Only defer the mesh update; don't reassign a preset or
    // emit another OBody event. RaceMenu workers can then enqueue skin updates without blocking.
    const auto id = ref->GetFormID();
    if (!StageCurrent([self, handle = ref->GetHandle(), id] {
            const auto target = handle.get();
            if (!target || target->GetFormID() != id || !target->Is3DLoaded())
                return;
            SKSE::log::info("VR OBody: applying post-dispatch morphs for {:08X}", id);
            originalApply(self, target.get(), true);
            SKSE::log::info("VR OBody: morphs returned for {:08X}", id);
        }))
        SKSE::log::warn("VR OBody: skipped locked morph update for {:08X}; unverified dispatch", id);
}

bool HookMorphs()
{
    const auto skee = GetModuleHandleW(L"skeevr.dll");
    obody = GetModuleHandleW(L"OBody.dll");
    if (!skee || !obody)
        return false;

    SKEE::InterfaceExchangeMessage exchange{};
    SKSE::GetMessagingInterface()->Dispatch(exchange.kMessage_ExchangeInterface, &exchange,
                                             sizeof(exchange), "skee");
    auto *body = exchange.interfaceMap ? exchange.interfaceMap->QueryInterface("BodyMorph") : nullptr;
    if (!body || body->GetVersion() != 4)
        return false;

    auto *slot = *reinterpret_cast<void ***>(body) + applySlot;
    if (!InModule(slot, skee))
        return false;

    // Publish a single aligned pointer. Never replace another plugin's hook.
    auto *expected = *slot;
    if (!InModule(expected, skee))
        return false;
    originalApply = reinterpret_cast<Apply>(expected);
    DWORD protection{};
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &protection))
        return false;
    auto *replacement = reinterpret_cast<void *>(&ApplyMorphs);
    const bool swapped = InterlockedCompareExchangePointer(slot, replacement, expected) == expected;
    DWORD ignored{};
    if (!VirtualProtect(slot, sizeof(void *), protection, &ignored))
    {
        if (swapped)
            InterlockedCompareExchangePointer(slot, expected, replacement);
        VirtualProtect(slot, sizeof(void *), protection, &ignored);
        return false;
    }
    return swapped;
}
} // namespace

void InstallOBodyBridge()
{
    if (HookMorphs())
        SKSE::log::info("VR OBody: post-dispatch morph bridge enabled");
    else
        SKSE::log::warn("VR OBody: could not verify RaceMenu BodyMorph v4; bridge disabled");
}
} // namespace CCA::VRDispatch
