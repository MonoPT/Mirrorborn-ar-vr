#include "VRDispatch.h"
#include "pch.h"

#include <Windows.h>
#include <intrin.h>

namespace CCA::VRDispatch
{
namespace
{
// SKSEVR is read-only. The engine's ReleaseSemaphore import provides the post-dispatch boundary.
constexpr std::uintptr_t releaseSlot = 0x157F3F8;
constexpr std::uintptr_t releaseReturn = 0x5C9FCB;
constexpr std::uintptr_t siteA = 0x5BB273;
constexpr std::uintptr_t siteB = 0x5BC121;
constexpr std::uintptr_t queueLock = 0x161348;
std::uintptr_t game{}, skse{};
std::recursive_mutex *state{};
std::atomic_bool installed{};
std::atomic_uint64_t generation{};

// SKSE serializes marker callbacks. Do not wait for an appearance rebuild while holding its lock.
struct Batch
{
    std::uint64_t token{};
    HANDLE semaphore{};
    std::vector<std::function<void()>> jobs;
};
std::mutex batchLock;
Batch pending;
std::atomic<DWORD> owner{};
bool draining{};

template <class T> bool Read(std::uintptr_t address, T &value)
{
    SIZE_T bytes{};
    return ReadProcessMemory(GetCurrentProcess(),
                             reinterpret_cast<const void *>(address),
                             &value,
                             sizeof(value),
                             &bytes) &&
           bytes == sizeof(value);
}

template <class T> bool Matches(std::uintptr_t address, T expected)
{
    T actual{};
    return Read(address, actual) && actual == expected;
}

// FNV-1a fingerprints of relocation-free instruction ranges from the 1.4.15 / 2.0.12 dump.
template <std::size_t N> bool CodeMatches(std::uintptr_t address, std::uint64_t expected)
{
    std::array<std::uint8_t, N> code{};
    if (!Read(address, code))
        return false;
    std::uint64_t hash = 14695981039346656037ULL;
    for (auto byte : code)
        hash = (hash ^ byte) * 1099511628211ULL;
    return hash == expected;
}

bool CheckSite(std::uintptr_t ret, std::uint64_t before)
{
    // Engine wait, reload queue, E8 rel32 to SKSE's FF25 [rip+0] branch island.
    std::int32_t disp{};
    if (!CodeMatches<19>(game + ret - 24, before) || !Matches(game + ret - 5, std::uint8_t{0xE8}) ||
        !Read(game + ret - 4, disp))
        return false;
    const auto stub = game + ret + disp;
    return Matches(stub, std::array<std::uint8_t, 6>{0xFF, 0x25, 0, 0, 0, 0}) &&
           Matches(stub + 6, skse + 0x220B0);
}

bool Verified()
{
    return CheckSite(siteA, 0x4661C182F48D5819ULL) && CheckSite(siteB, 0x55DB1F37D86F8118ULL) &&
           CodeMatches<12>(game + siteA, 0x5A91105A1193E2A3ULL) &&
           CodeMatches<16>(game + siteB, 0x45CCBCCE2A3FC714ULL) &&
           CodeMatches<37>(game + 0x5CA010, 0xA3A733D5E5F1E0FDULL) &&
           CodeMatches<41>(game + 0x5C9FB0, 0x3A71B21874A7D3B2ULL) &&
           CodeMatches<0xD4>(skse + 0x220B0, 0xD065143E050F9592ULL) &&
           Matches(skse + 0x15DB18, game) && Matches(skse + 0xE6068, &::EnterCriticalSection) &&
           Matches(skse + 0xE60E8, &::LeaveCriticalSection);
}

HANDLE EngineSemaphore()
{
    std::uintptr_t pool{}, queue{};
    HANDLE handle{};
    if (Read(game + 0x2FFD778, pool) && pool && Read(pool + 8, queue) && queue &&
        Matches(queue, game + 0x16C54B8) && Read(queue + 0x28, handle))
        return handle;
    return nullptr;
}

bool DispatcherFrame()
{
    std::array<void *, 64> frames{};
    const auto count =
        CaptureStackBackTrace(0, static_cast<DWORD>(frames.size()), frames.data(), nullptr);
    if (count == frames.size())
        return false;
    bool found = false;
    for (std::size_t i = 0; i < count; ++i)
    {
        if (reinterpret_cast<std::uintptr_t>(frames[i]) != skse + 0x22153)
            continue;
        if (found || i + 1 == count)
            return false;
        const auto caller = reinterpret_cast<std::uintptr_t>(frames[i + 1]);
        if (caller != game + siteA && caller != game + siteB)
            return false;
        found = true;
    }
    return found;
}

void Drain(HANDLE handle, LONG count, LONG *previous)
{
    Batch batch;
    {
        std::scoped_lock lock{batchLock};
        if (draining || owner.load() != GetCurrentThreadId())
            return;
        draining = true;
        batch = std::exchange(pending, Batch{});
        owner.store(0);
    }
    struct Finish
    {
        ~Finish()
        {
            std::scoped_lock lock{batchLock};
            draining = false;
        }
    } finish;

    if (count != 1 || previous || batch.semaphore != handle || EngineSemaphore() != handle ||
        !Verified())
    {
        SKSE::log::error("VR appearance batch cancelled: engine dispatch context changed");
        return;
    }
    for (auto &job : batch.jobs)
    {
        // Serialize the generation check and the complete operation with load/reset. Never hold
        // batchLock here: a RaceMenu worker can submit SKSE tasks during DoReset3D.
        std::scoped_lock lock{*state};
        if (batch.token != generation.load())
        {
            SKSE::log::info("VR appearance batch cancelled by game transition");
            return;
        }
        CRITICAL_SECTION snapshot{};
        if (!Read(skse + queueLock, snapshot) ||
            reinterpret_cast<std::uintptr_t>(snapshot.OwningThread) == GetCurrentThreadId())
        {
            SKSE::log::error("VR appearance batch cancelled: SKSE queue release not verified");
            return;
        }
        SKSE::log::info("VR appearance: running post-dispatch, SKSE queue owner={}, generation={}",
                        reinterpret_cast<std::uintptr_t>(snapshot.OwningThread),
                        batch.token);
        job();
        SKSE::log::info("VR appearance: post-dispatch task returned");
    }
}

__declspec(noinline) BOOL WINAPI Release(HANDLE handle, LONG count, LONG *previous)
{
    // Both verified engine paths arrive here after SKSE has returned, before the engine signals
    // its semaphore. All unrelated releases must go straight through, including nested calls.
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == game + releaseReturn &&
        owner.load() == GetCurrentThreadId())
    {
        const auto error = GetLastError();
        try
        {
            Drain(handle, count, previous);
        }
        catch (...)
        {
            try
            {
                SKSE::log::error("VR appearance batch aborted by exception");
            }
            catch (...)
            {
                OutputDebugStringA("Mirrorborn: VR appearance batch aborted by exception\n");
            }
        }
        SetLastError(error);
    }
    return ::ReleaseSemaphore(handle, count, previous);
}

bool Stage(std::uint64_t token, std::function<void()> job)
{
    if (token != generation.load())
        return false;
    const auto thread = GetCurrentThreadId();
    const auto semaphore = EngineSemaphore();
    CRITICAL_SECTION snapshot{};
    if (!semaphore || !Verified() || !Matches(game + releaseSlot, &Release) || !DispatcherFrame() ||
        !Read(skse + queueLock, snapshot) || snapshot.RecursionCount != 1 ||
        reinterpret_cast<std::uintptr_t>(snapshot.OwningThread) != thread)
        return false;

    std::scoped_lock lock{batchLock};
    if (draining || token != generation.load() ||
        (owner.load() &&
         (owner.load() != thread || pending.semaphore != semaphore || pending.token != token)))
        return false;
    try
    {
        pending.jobs.push_back(std::move(job));
    }
    catch (const std::bad_alloc &)
    {
        return false;
    }
    pending.token = token;
    pending.semaphore = semaphore;
    owner.store(thread);
    return true;
}

bool InstallRelease()
{
    auto *slot = reinterpret_cast<void *volatile *>(game + releaseSlot);
    auto *address = reinterpret_cast<void *>(game + releaseSlot);
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(address, &region, sizeof(region)) ||
        region.AllocationBase != reinterpret_cast<void *>(game) || region.Type != MEM_IMAGE ||
        (region.Protect != PAGE_READONLY && region.Protect != PAGE_READWRITE) ||
        !Matches(game + releaseSlot, &::ReleaseSemaphore))
        return false;

    // Publish one aligned pointer, not a multi-byte call instruction on an active dispatch path.
    HMODULE pinned{};
    DWORD old{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&Release),
                            &pinned) ||
        !VirtualProtect(address, sizeof(void *), PAGE_READWRITE, &old))
        return false;
    auto *original = reinterpret_cast<void *>(&::ReleaseSemaphore);
    auto *replacement = reinterpret_cast<void *>(&Release);
    const bool swapped = InterlockedCompareExchangePointer(slot, replacement, original) == original;
    DWORD ignored{};
    if (!VirtualProtect(address, sizeof(void *), old, &ignored))
    {
        if (swapped)
            InterlockedCompareExchangePointer(slot, original, replacement);
        VirtualProtect(address, sizeof(void *), old, &ignored);
        return false;
    }
    return swapped;
}
} // namespace

bool Install(std::uint32_t skseVersion, std::recursive_mutex &stateLock)
{
    static std::atomic_flag attempted{};
    if (!REL::Module::IsVR() || attempted.test_and_set() || !GetModuleHandleW(L"skeevr.dll"))
        return false;
    game = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    skse = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"sksevr_1_4_15.dll"));
    state = &stateLock;
    if (REL::Module::get().version() != REL::Version{1, 4, 15, 0} || skseVersion != 0x020000C0 ||
        !game || !skse || !Verified() || !InstallRelease())
    {
        SKSE::log::error("VR appearance scheduling disabled: cannot verify RaceMenu workaround; no "
                         "locked fallback");
        return false;
    }
    installed.store(true);
    SKSE::log::info("VR appearance scheduling: RaceMenu post-dispatch workaround enabled");
    return true;
}

bool OwnsTaskLock()
{
    CRITICAL_SECTION snapshot{};
    return installed.load() && Read(skse + queueLock, snapshot) &&
           reinterpret_cast<std::uintptr_t>(snapshot.OwningThread) == GetCurrentThreadId();
}

bool StageCurrent(std::function<void()> operation)
{
    // Already inside a task. Enqueuing another SKSE task here would run under the same lock.
    return installed.load() && Stage(generation.load(), std::move(operation));
}

bool Queue(std::function<void()> operation)
{
    auto *tasks = SKSE::GetTaskInterface();
    if (!tasks)
        return false;
    if (!REL::Module::IsVR() || !GetModuleHandleW(L"skeevr.dll"))
    {
        tasks->AddTask(std::move(operation));
        return true;
    }
    if (!installed.load() || !Matches(game + releaseSlot, &Release))
    {
        SKSE::log::error("Cannot queue VR appearance: post-dispatch hook unavailable");
        return false;
    }
    tasks->AddTask(
        [token = generation.load(), job = std::move(operation)]() mutable
        {
            if (!Stage(token, std::move(job)))
            {
                SKSE::log::warn(
                    "VR appearance cancelled: stale request or unverified/overlapping dispatcher");
            }
        });
    return true;
}

void Cancel()
{
    std::scoped_lock lock{batchLock};
    ++generation;
    pending = {};
    owner.store(0);
}
} // namespace CCA::VRDispatch
