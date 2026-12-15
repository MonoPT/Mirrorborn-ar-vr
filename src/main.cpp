#include "pch.h"
#include "VRDispatch.h"

#include <Windows.h>
#include <filesystem>
#include <spdlog/sinks/basic_file_sink.h>

namespace OBody::API
{
	using RE::Actor;
	using RE::TESForm;
}
#include "OBodyAPI.h"

using namespace REL::literals;

namespace CCA
{
	constexpr std::string_view kPluginName = "Mirrorborn";
	constexpr std::string_view kPluginVersion = "1.0.0";
	constexpr std::uint32_t kSerializationID = 0x4D52424E;      // MRBN
	constexpr std::uint32_t kAppearanceRecord = 0x4D524150;     // MRAP
	constexpr std::uint32_t kAppearanceVersion = 4;
	constexpr std::size_t kTraversalLimit = 4096;
	std::uint32_t g_skseVersion{};

	void InitializeLogger()
	{
		const auto log_directory = SKSE::log::log_directory();
		if (!log_directory) {
			throw std::runtime_error("Could not resolve the SKSE log directory");
		}

		std::filesystem::create_directories(*log_directory);
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*log_directory / "Mirrorborn.log").string(), true);
		auto logger = std::make_shared<spdlog::logger>("Mirrorborn", std::move(sink));
		logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] [thread %t] %v");
		spdlog::set_default_logger(std::move(logger));
		spdlog::set_level(spdlog::level::info);
		spdlog::flush_on(spdlog::level::info);
	}

	constexpr std::uint32_t kBodyRecord = 0x4D524F42;  // MROB
	constexpr std::uint32_t kMaxPresetLength = 4096;

	struct BodyIntegration final : OBody::API::IOBodyReadinessEventListener, OBody::API::IActorChangeEventListener
	{
		OBody::API::IPluginInterface* api{};
		std::atomic_bool ready{};

		std::atomic_uint64_t revision{};
		bool listening{};

		void OBodyIsReady() override
		{
			ready = true;
			if (!listening && api) {
				listening = api->RegisterEventListener(*this);
				SKSE::log::info("OBody preset listener registered: {}", listening);
			}
		}

		void OBodyIsNoLongerReady() override
		{
			ready = false;
			++revision;
		}

		void QueueMenuRefresh(RE::Actor* actor, OBody::API::IPluginInterfaceVersionIndependent* sender, std::string_view preset);

		OnActorGenerated::Response OnActorGenerated(RE::Actor* actor, OnActorGenerated::Flags, OnActorGenerated::Payload& event) override
		{
			QueueMenuRefresh(actor, event.responsiblePluginInterface, event.presetName);
			return OnActorGenerated::Response::None;
		}

		OnActorPresetChangedWithoutGeneration::Response OnActorPresetChangedWithoutGeneration(
			RE::Actor* actor, OnActorPresetChangedWithoutGeneration::Flags flags, OnActorPresetChangedWithoutGeneration::Payload& event) override
		{
			if (!(flags & OnActorPresetChangedWithoutGeneration::PresetWasUnassigned)) {
				QueueMenuRefresh(actor, event.responsiblePluginInterface, event.presetName);
			}
			return OnActorPresetChangedWithoutGeneration::Response::None;
		}

		void Request()
		{
			OBody::API::SKSEMessages::RequestPluginInterface request{ OBody::API::PluginAPIVersion::v1, &api, this };
			SKSE::GetMessagingInterface()->Dispatch(request.type, &request, sizeof(request), "OBody");
			SKSE::log::info("Optional OBody API available: {}", api != nullptr);
		}

		std::string Preset(RE::Actor* actor) const
		{
			OBody::API::PresetAssignmentInformation info{};
			api->GetPresetAssignedToActor(actor, info);
			return std::string{ info.presetName };
		}

		void Assign(RE::PlayerCharacter* player, std::string_view preset) const
		{
			OBody::API::AssignPresetPayload payload{};
			payload.presetName = preset;
			if (!api->AssignPresetToActor(player, payload)) {
				SKSE::log::warn("OBody could not assign player preset '{}'", preset);
			}
		}

		std::string DonorPreset(RE::Actor* actor, RE::TESNPC* base) const
		{
			if (actor) {
				return Preset(actor);
			}
			// Search and recent entries identify a base, not a specific reference.
			RE::NiPointer<RE::Actor> match;
			if (auto* lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& handle : lists->highActorHandles) {
					const auto candidate = handle.get();
					if (candidate && candidate->GetActorBase() == base) {
						if (match) {
							return {};
						}
						match = candidate;
					}
				}
			}
			return match ? Preset(match.get()) : std::string{};
		}
	} g_body;

	struct OriginalMetrics
	{
		float effectiveScale{ 1.0F };
		float weight{ 50.0F };
		std::optional<std::string> preset{};  // Empty string means explicitly unassigned.
	};

	struct AppearanceState
	{
		bool active{ false };
		RE::TESNPC* playerBase{ nullptr };
		RE::TESNPC* sourceBase{ nullptr };
		RE::TESRace* sourceRace{ nullptr };
		float sourceEffectiveScale{ 1.0F };
		OriginalMetrics original{};
	};

	struct PendingState
	{
		bool present{ false };
		RE::TESNPC* sourceBase{ nullptr };
		RE::TESRace* sourceRace{ nullptr };
		RE::TESRace* legacyOriginalRace{ nullptr };
		float sourceEffectiveScale{ 1.0F };
		OriginalMetrics original{};
	};

	struct SerializedAppearanceV4
	{
		RE::FormID sourceBaseID{ 0 };
		RE::FormID sourceRaceID{ 0 };
		float sourceEffectiveScale{ 1.0F };
		float originalEffectiveScale{ 1.0F };
		float originalWeight{ 50.0F };
	};
	static_assert(sizeof(SerializedAppearanceV4) == 20);

	struct SerializedAppearanceV3
	{
		RE::FormID sourceBaseID{ 0 };
		RE::FormID sourceRaceID{ 0 };
		float sourceEffectiveScale{ 1.0F };
		float originalEffectiveScale{ 1.0F };
		float originalWeight{ 50.0F };
		RE::FormID originalPlayerRaceID{ 0 };
	};
	static_assert(sizeof(SerializedAppearanceV3) == 24);

	struct OperationResult
	{
		bool success{ false };
		std::string message;
	};

	struct TransformCopyResult
	{
		std::size_t firstPersonMatches{ 0 };
		std::size_t thirdPersonMatches{ 0 };
		bool truncated{ false };
		std::string warning;
	};

	std::recursive_mutex g_stateLock;
	AppearanceState g_state;
	PendingState g_pending;
	std::atomic_bool g_hooksInstalled{ false };
	std::atomic_bool g_commandRegistered{ false };

	using FaceBuilder_t = void (*)(RE::TESNPC*, RE::Actor*);
	using BodyRootBuilder_t = void (*)(RE::TESNPC*, RE::NiPointer<RE::NiNode>*, void*);
	using BodyAttach_t = void (*)(RE::TESNPC*, RE::Actor*, RE::NiPointer<RE::NiNode>*);

	FaceBuilder_t g_originalFaceBuilder{ nullptr };
	BodyRootBuilder_t g_originalBodyRootBuilder{ nullptr };
	BodyAttach_t g_originalBodyAttach{ nullptr };

	[[nodiscard]] bool IsFiniteInRange(float a_value, float a_min, float a_max) noexcept
	{
		return std::isfinite(a_value) && a_value >= a_min && a_value <= a_max;
	}

	[[nodiscard]] bool SetActorScale(RE::Actor* a_actor, float a_scale)
	{
		auto* process = a_actor->GetActorRuntimeData().currentProcess;
		if (!process) {
			return false;
		}
		REL::Relocation<void(RE::AIProcess*, RE::Actor*, float)> setBaseScale{ RE::Offset::AIProcess::SetBaseScale };
		setBaseScale(process, a_actor, a_scale);
		return true;
	}

	void ConsolePrint(std::string_view a_message)
	{
		if (REL::Module::IsVR()) {
			SKSE::log::info("{}", a_message);
			return;
		}
		if (auto* console = RE::ConsoleLog::GetSingleton()) {
			const std::string text{ a_message };
			console->Print("%s", text.c_str());
		}
	}

	template <class... Args>
	void ConsolePrint(std::format_string<Args...> a_format, Args&&... a_args)
	{
		ConsolePrint(std::format(a_format, std::forward<Args>(a_args)...));
	}

	[[nodiscard]] std::string FormName(const RE::TESForm* a_form)
	{
		if (!a_form) {
			return "<none>";
		}
		const char* name = a_form->GetName();
		return name && *name ? std::string{ name } : std::format("Form {:08X}", a_form->GetFormID());
	}

	[[nodiscard]] std::string NormalizeArgument(const char* a_argument)
	{
		std::string value = a_argument ? a_argument : "";
		const auto first = value.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) {
			return {};
		}
		value.erase(0, first);
		if (const auto last = value.find_first_of(" \t\r\n"); last != std::string::npos) {
			value.resize(last);
		}
		std::ranges::transform(value, value.begin(), [](unsigned char a_ch) {
			return static_cast<char>(std::tolower(a_ch));
		});
		return value;
	}

	[[nodiscard]] bool UsesDefaultBehaviorGraph(const RE::TESRace* a_race, RE::SEX a_sex)
	{
		if (!a_race || (a_sex != RE::SEX::kMale && a_sex != RE::SEX::kFemale)) {
			return false;
		}
		const char* graphPath = a_race->behaviorGraphs[a_sex].GetModel();
		if (!graphPath || !*graphPath) {
			return false;
		}
		std::string graph{ graphPath };
		std::ranges::transform(graph, graph.begin(), [](unsigned char a_ch) {
			return static_cast<char>(std::tolower(a_ch));
		});
		if (graph.size() < 4) {
			return false;
		}
		graph.resize(graph.size() - 4);  // Match the original mod's extension-agnostic check.
		const std::string_view expected = a_sex == RE::SEX::kFemale ? "defaultfemale" : "defaultmale";
		return graph.ends_with(expected);
	}

	[[nodiscard]] std::optional<std::string> ValidateCompatibility(
		RE::PlayerCharacter* a_player,
		RE::TESNPC* a_playerBase,
		RE::Actor* a_sourceActor,
		RE::TESNPC* a_sourceBase,
		RE::TESRace* a_sourceRace,
		float a_sourceEffectiveScale)
	{
		if (!g_hooksInstalled.load()) {
			return "the appearance hooks are not installed; see the Mirrorborn log";
		}
		if (!a_player || !a_playerBase || !a_sourceBase || !a_sourceRace) {
			return "the player or donor base data is unavailable";
		}
		if (a_sourceBase == a_playerBase || a_sourceBase->IsPlayer()) {
			return "the player cannot be used as an appearance donor";
		}
		if (a_sourceBase->IsDeleted() || a_sourceRace->IsDeleted()) {
			return "the donor uses a deleted base or race record";
		}
		if (a_sourceBase->IsDynamicForm() || a_sourceRace->IsDynamicForm()) {
			return "temporary/dynamic donor forms cannot be persisted safely";
		}
		if (a_sourceBase->race != a_sourceRace) {
			return "the donor base and race no longer agree";
		}
		if (a_playerBase->race == nullptr) {
			return "the player race is unavailable";
		}
		if (a_sourceRace->IsChildRace() || a_playerBase->race->IsChildRace()) {
			return "child races are not supported";
		}
		const auto sourceSex = a_sourceBase->GetSex();
		const auto playerSex = a_playerBase->GetSex();
		if (sourceSex != playerSex || (sourceSex != RE::SEX::kMale && sourceSex != RE::SEX::kFemale)) {
			return "the donor and player must have the same supported sex";
		}
		if (!UsesDefaultBehaviorGraph(a_sourceRace, sourceSex) ||
			!UsesDefaultBehaviorGraph(a_playerBase->race, playerSex)) {
			return "both races must use a defaultmale/defaultfemale humanoid behavior graph";
		}
		const char* skeleton = a_sourceRace->skeletonModels[sourceSex].GetModel();
		if (!skeleton || !*skeleton) {
			return "the donor race has no skeleton model";
		}
		if (!IsFiniteInRange(a_sourceBase->weight, 0.0F, 100.0F)) {
			return "the donor has an invalid weight";
		}
		if (!IsFiniteInRange(a_sourceEffectiveScale, 0.05F, 20.0F)) {
			return "the donor has an invalid effective scale";
		}
		if (!IsFiniteInRange(a_playerBase->GetHeight(), 0.05F, 20.0F)) {
			return "the player base has an invalid height multiplier";
		}
		if (a_player->IsOnMount()) {
			return "dismount before changing appearance";
		}
		if (a_sourceActor && a_sourceActor->IsOnMount()) {
			return "the selected donor must be dismounted";
		}
		return std::nullopt;
	}

	[[nodiscard]] bool StateReadyForHooksLocked(RE::PlayerCharacter* a_player) noexcept
	{
		return g_state.active && a_player && g_state.playerBase && g_state.sourceBase && g_state.sourceRace &&
			!g_state.sourceBase->IsDeleted() && !g_state.sourceRace->IsDeleted() &&
			g_state.sourceBase->race == g_state.sourceRace;
	}

	class ScopedDonorContext
	{
	public:
		explicit ScopedDonorContext(bool a_requested) :
			_lock(g_stateLock)
		{
			if (!a_requested) {
				return;
			}
			_player = RE::PlayerCharacter::GetSingleton();
			if (!StateReadyForHooksLocked(_player)) {
				return;
			}
			_playerBase = g_state.playerBase;
			_sourceBase = g_state.sourceBase;
			_sourceRace = g_state.sourceRace;
			_oldObject = _player->data.objectReference;
			_oldPlayerRace = _playerBase->race;
			_oldSourceRaceSkin = _sourceRace->skin;

			if (_sourceBase->skin) {
				_sourceRace->skin = _sourceBase->skin;
			}
			_playerBase->race = _sourceRace;
			_player->data.objectReference = _sourceBase;
			_enabled = true;
		}

		~ScopedDonorContext()
		{
			if (!_enabled) {
				return;
			}
			_player->data.objectReference = _oldObject;
			_playerBase->race = _oldPlayerRace;
			_sourceRace->skin = _oldSourceRaceSkin;
		}

		ScopedDonorContext(const ScopedDonorContext&) = delete;
		ScopedDonorContext& operator=(const ScopedDonorContext&) = delete;

		[[nodiscard]] bool Enabled() const noexcept { return _enabled; }
		[[nodiscard]] RE::TESNPC* SourceBase() const noexcept { return _sourceBase; }

	private:
		std::unique_lock<std::recursive_mutex> _lock;
		RE::PlayerCharacter* _player{ nullptr };
		RE::TESNPC* _playerBase{ nullptr };
		RE::TESNPC* _sourceBase{ nullptr };
		RE::TESRace* _sourceRace{ nullptr };
		RE::TESBoundObject* _oldObject{ nullptr };
		RE::TESRace* _oldPlayerRace{ nullptr };
		RE::TESObjectARMO* _oldSourceRaceSkin{ nullptr };
		bool _enabled{ false };
	};

	class ScopedPlayerFormIDSpoof
	{
	public:
		explicit ScopedPlayerFormIDSpoof(RE::Actor* a_actor) :
			_actor(a_actor)
		{
			if (_actor && _actor->formID == 0x14) {
				_original = _actor->formID;
				_actor->formID = 0;
				_enabled = true;
			}
		}

		~ScopedPlayerFormIDSpoof()
		{
			if (_enabled) {
				_actor->formID = _original;
			}
		}

		ScopedPlayerFormIDSpoof(const ScopedPlayerFormIDSpoof&) = delete;
		ScopedPlayerFormIDSpoof& operator=(const ScopedPlayerFormIDSpoof&) = delete;

	private:
		RE::Actor* _actor{ nullptr };
		RE::FormID _original{ 0 };
		bool _enabled{ false };
	};

	[[nodiscard]] bool GeometryConflictsWithWornMask(RE::BSGeometry* a_geometry, std::uint32_t a_wornMask)
	{
		if (!a_geometry) {
			return false;
		}
		auto* skin = a_geometry->GetGeometryRuntimeData().skinInstance.get();
		auto* dismember = netimmerse_cast<RE::BSDismemberSkinInstance*>(skin);
		if (!dismember) {
			return false;
		}
		const auto& runtime = dismember->GetRuntimeData();
		if (!runtime.partitions || runtime.numPartitions <= 0 || runtime.numPartitions > 512) {
			return false;
		}
		for (std::int32_t i = 0; i < runtime.numPartitions; ++i) {
			const auto slot = runtime.partitions[i].slot;
			if (((a_wornMask & 0x2) != 0 && (slot == 31 || slot == 131)) ||
				((a_wornMask & 0x800) != 0 && (slot == 41 || slot == 141))) {
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] bool SubtreeConflictsWithWornMask(RE::NiAVObject* a_root, std::uint32_t a_wornMask)
	{
		if (!a_root) {
			return false;
		}
		std::vector<RE::NiAVObject*> stack;
		stack.reserve(64);
		stack.push_back(a_root);
		std::size_t visited = 0;
		while (!stack.empty() && visited++ < kTraversalLimit) {
			auto* object = stack.back();
			stack.pop_back();
			if (GeometryConflictsWithWornMask(object->AsGeometry(), a_wornMask)) {
				return true;
			}
			if (auto* node = object->AsNode()) {
				const auto& children = node->GetChildren();
				const auto count = std::min<std::size_t>(children.capacity(), kTraversalLimit - std::min(visited, kTraversalLimit));
				for (std::size_t i = 0; i < count; ++i) {
					if (auto* child = children[static_cast<std::uint16_t>(i)].get()) {
						stack.push_back(child);
					}
				}
			}
		}
		return false;
	}

	std::size_t StripConflictingArmorNodes(RE::Actor* a_actor, RE::NiNode* a_root)
	{
		if (!a_actor || !a_root) {
			return 0;
		}
		auto* changes = a_actor->GetInventoryChanges(true);
		if (!changes) {
			return 0;
		}
		const auto wornMask = changes->GetWornMask();
		if ((wornMask & 0x802) == 0) {
			return 0;
		}
		std::vector<RE::NiPointer<RE::NiAVObject>> detach;
		const auto& children = a_root->GetChildren();
		const auto count = std::min<std::size_t>(children.capacity(), kTraversalLimit);
		detach.reserve(std::min<std::size_t>(count, 32));
		for (std::size_t i = 0; i < count; ++i) {
			if (auto* child = children[static_cast<std::uint16_t>(i)].get(); child && SubtreeConflictsWithWornMask(child, wornMask)) {
				detach.emplace_back(child);
			}
		}
		for (const auto& child : detach) {
			a_root->DetachChild(child.get());
		}
		return detach.size();
	}

	TransformCopyResult CopySkeletonTransforms(RE::PlayerCharacter* a_player, RE::TESRace* a_sourceRace, RE::SEX a_sex)
	{
		TransformCopyResult result;
		if (!a_player || !a_sourceRace || (a_sex != RE::SEX::kMale && a_sex != RE::SEX::kFemale)) {
			result.warning = "invalid skeleton transform input";
			return result;
		}
		const char* modelPath = a_sourceRace->skeletonModels[a_sex].GetModel();
		if (!modelPath || !*modelPath) {
			result.warning = "donor skeleton path is empty";
			return result;
		}

		RE::NiPointer<RE::NiNode> sourceRoot;
		const RE::BSModelDB::DBTraits::ArgsType args{};
		SKSE::log::info("Diagnostic: demanding donor skeleton {}", modelPath);
		const auto error = RE::BSModelDB::Demand(modelPath, sourceRoot, args);
		SKSE::log::info("Diagnostic: donor skeleton demand returned {}", std::to_underlying(error));
		if (error != RE::BSResource::ErrorCode::kNone || !sourceRoot) {
			result.warning = std::format("could not load donor skeleton '{}' (error {})", modelPath, std::to_underlying(error));
			return result;
		}

		SKSE::log::info("Diagnostic: copying donor skeleton transforms");
		std::array<RE::NiAVObject*, 2> targets{ a_player->Get3D(true), a_player->Get3D(false) };
		std::vector<RE::NiAVObject*> stack;
		stack.reserve(256);
		const auto& sourceChildren = sourceRoot->GetChildren();
		for (std::size_t i = 0, count = std::min<std::size_t>(sourceChildren.capacity(), kTraversalLimit); i < count; ++i) {
			if (auto* child = sourceChildren[static_cast<std::uint16_t>(i)].get()) {
				stack.push_back(child);
			}
		}

		std::size_t visited = 0;
		while (!stack.empty() && visited++ < kTraversalLimit) {
			auto* source = stack.back();
			stack.pop_back();
			if (!source->name.empty()) {
				for (std::size_t targetIndex = 0; targetIndex < targets.size(); ++targetIndex) {
					if (auto* targetRoot = targets[targetIndex]) {
						if (auto* target = targetRoot->GetObjectByName(source->name)) {
							target->local = source->local;
							if (targetIndex == 0) {
								++result.firstPersonMatches;
							} else {
								++result.thirdPersonMatches;
							}
						}
					}
				}
			}
			if (auto* node = source->AsNode()) {
				const auto& children = node->GetChildren();
				const auto count = std::min<std::size_t>(children.capacity(), kTraversalLimit - std::min(visited, kTraversalLimit));
				for (std::size_t i = 0; i < count; ++i) {
					if (auto* child = children[static_cast<std::uint16_t>(i)].get()) {
						stack.push_back(child);
					}
				}
			}
		}
		result.truncated = !stack.empty();
		RE::NiUpdateData update{ 0.0F, RE::NiUpdateData::Flag::kDirty };
		for (auto* target : targets) {
			if (target) {
				target->UpdateWorldData(std::addressof(update));
			}
		}
		SKSE::log::info("Diagnostic: skeleton transform copy completed (1P={}, 3P={})", result.firstPersonMatches, result.thirdPersonMatches);
		return result;
	}

	void FaceBuilderHook(RE::TESNPC* a_base, RE::Actor* a_actor)
	{
		const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
		if (isPlayer) {
			SKSE::log::info("Diagnostic: player face hook waiting for donor context");
		}
		ScopedDonorContext context{ isPlayer };
		if (isPlayer) {
			SKSE::log::info("Diagnostic: player face builder entering (copy={})", context.Enabled());
		}
		g_originalFaceBuilder(context.Enabled() ? context.SourceBase() : a_base, a_actor);
		if (isPlayer) {
			SKSE::log::info("Diagnostic: player face builder returned");
		}
	}

	void BodyRootBuilderHook(RE::TESNPC* a_base, RE::NiPointer<RE::NiNode>* a_root, void* a_processData)
	{
		bool isPlayerBase = false;
		{
			std::scoped_lock lock{ g_stateLock };
			isPlayerBase = g_state.active && a_base == g_state.playerBase;
		}
		ScopedDonorContext context{ isPlayerBase };
		if (isPlayerBase) {
			SKSE::log::info("Diagnostic: player body root builder entering (copy={})", context.Enabled());
		}
		g_originalBodyRootBuilder(context.Enabled() ? context.SourceBase() : a_base, a_root, a_processData);
		if (isPlayerBase) {
			SKSE::log::info("Diagnostic: player body root builder returned");
		}
	}

	void BodyAttachHook(RE::TESNPC* a_base, RE::Actor* a_actor, RE::NiPointer<RE::NiNode>* a_root)
	{
		const bool isPlayer = a_actor == RE::PlayerCharacter::GetSingleton();
		if (isPlayer) {
			SKSE::log::info("Diagnostic: player body attach hook waiting for donor context");
		}
		ScopedDonorContext context{ isPlayer };
		if (isPlayer) {
			SKSE::log::info("Diagnostic: player body attach entered (copy={})", context.Enabled());
		}
		if (context.Enabled()) {
			SKSE::log::info("Diagnostic: checking conflicting armor nodes");
			const auto stripped = StripConflictingArmorNodes(a_actor, a_root ? a_root->get() : nullptr);
			if (stripped > 0) {
				SKSE::log::debug("Removed {} conflicting armor root node(s) during player rebuild", stripped);
			}
			SKSE::log::info("Diagnostic: calling donor body attach (stripped={})", stripped);
			ScopedPlayerFormIDSpoof spoof{ a_actor };
			g_originalBodyAttach(context.SourceBase(), a_actor, a_root);
			SKSE::log::info("Diagnostic: donor body attach returned");
			return;
		}
		g_originalBodyAttach(a_base, a_actor, a_root);
		if (isPlayer) {
			SKSE::log::info("Diagnostic: normal player body attach returned");
		}
	}

	struct HookSpec
	{
		std::string_view name;
		std::uintptr_t site{ 0 };
		std::uintptr_t expectedTarget{ 0 };
		std::array<std::uint8_t, 5> expectedBytes{};
		std::uintptr_t decodedTarget{ 0 };
		bool chained{ false };
	};

	[[nodiscard]] bool ValidateHookSite(HookSpec& a_hook)
	{
		if (*reinterpret_cast<const std::uint8_t*>(a_hook.site) != 0xE8) {
			SKSE::log::critical("{} hook site {:X} is not a rel32 call", a_hook.name, a_hook.site);
			return false;
		}
		std::int32_t displacement = 0;
		std::memcpy(std::addressof(displacement), reinterpret_cast<const void*>(a_hook.site + 1), sizeof(displacement));
		a_hook.decodedTarget = a_hook.site + 5 + displacement;
		if (std::memcmp(reinterpret_cast<const void*>(a_hook.site), a_hook.expectedBytes.data(), a_hook.expectedBytes.size()) == 0 &&
			a_hook.decodedTarget == a_hook.expectedTarget) {
			return true;
		}

		const auto text = REL::Module::get().segment(REL::Segment::textx);
		const bool targetInsideSkyrimText = a_hook.decodedTarget >= text.address() &&
			a_hook.decodedTarget < text.address() + text.size();
		if (!targetInsideSkyrimText) {
			a_hook.chained = true;
			SKSE::log::warn("{} call site is already detoured outside Skyrim; chaining target {:X}", a_hook.name, a_hook.decodedTarget);
			return true;
		}

		SKSE::log::critical(
			"{} hook mismatch at {:X}: decoded {:X}, expected {:X}",
			a_hook.name,
			a_hook.site,
			a_hook.decodedTarget,
			a_hook.expectedTarget);
		return false;
	}

	bool g_vrFaceInstalled = false;

	void VRFaceProbe(RE::TESNPC* a_base, RE::Actor* a_actor)
	{
		static std::atomic_bool loggedFirstNPC{ false };
		static std::atomic_bool loggedPlayer{ false };
		const auto actorID = a_actor ? a_actor->GetFormID() : 0;
		const bool isPlayer = actorID == 0x14;
		FaceBuilderHook(a_base, a_actor);
		if (!(isPlayer ? loggedPlayer : loggedFirstNPC).exchange(true)) {
			SKSE::log::info("VR face probe: {} actor {:08X}", isPlayer ? "player" : "non-player", actorID);
		}
	}

	void InstallVRFaceProbe()
	{
		const auto& module = REL::Module::get();
		if (module.version() != REL::Version{ 1, 4, 15, 0 }) {
			SKSE::log::warn("VR face probe skipped: unexpected executable version");
			return;
		}

		const auto text = module.segment(REL::Segment::textx);
		const auto site = module.base() + 0x2A5AF0;
		const auto target = module.base() + 0x374950;
		constexpr std::array<std::uint8_t, 5> callBytes{ 0xE8, 0x5B, 0xEE, 0x0C, 0x00 };
		constexpr std::array<std::uint8_t, 9> entryBytes{ 0x48, 0x89, 0x4C, 0x24, 0x08, 0x55, 0x53, 0x56, 0x57 };
		const auto insideText = [&](std::uintptr_t a_address, std::size_t a_size) {
			return a_address >= text.address() && a_size <= text.size() &&
			       a_address - text.address() <= text.size() - a_size;
		};
		if (!insideText(site, callBytes.size()) || !insideText(target, entryBytes.size()) ||
			std::memcmp(reinterpret_cast<const void*>(site), callBytes.data(), callBytes.size()) != 0 ||
			std::memcmp(reinterpret_cast<const void*>(target), entryBytes.data(), entryBytes.size()) != 0) {
			SKSE::log::warn("VR face probe skipped: live code bytes did not match");
			return;
		}

		try {
			SKSE::AllocTrampoline(128);
			g_originalFaceBuilder = reinterpret_cast<FaceBuilder_t>(target);
			SKSE::GetTrampoline().write_call<5>(site, VRFaceProbe);
			g_vrFaceInstalled = true;
			SKSE::log::info("VR face hook installed");
		} catch (const std::exception& error) {
			SKSE::log::error("Could not install VR face probe: {}", error.what());
		}
	}

	void InspectVRBodyCalls()
	{
		const auto& module = REL::Module::get();
		if (module.version() != REL::Version{ 1, 4, 15, 0 }) {
			SKSE::log::warn("VR body probe skipped: unexpected executable version");
			return;
		}

		constexpr std::uintptr_t rebuildRVA = 0x65A140;
		constexpr std::uintptr_t attachRVA = 0x373880;
		constexpr std::size_t scanSize = 0x600;
		constexpr std::size_t callSize = 5;
		const auto base = module.base();
		const auto start = base + rebuildRVA;
		const auto text = module.segment(REL::Segment::textx);
		if (start < text.address() || scanSize > text.size() || start - text.address() > text.size() - scanSize) {
			SKSE::log::warn("VR body probe skipped: model rebuild range is outside executable code");
			return;
		}

		const auto* bytes = reinterpret_cast<const std::uint8_t*>(start);
		const auto targetAt = [&](std::size_t a_offset) {
			std::int32_t displacement = 0;
			std::memcpy(&displacement, bytes + a_offset + 1, sizeof(displacement));
			return start + a_offset + callSize + displacement;
		};
		bool foundAttach = false;
		for (std::size_t offset = 0; offset + callSize <= scanSize; ++offset) {
			if (bytes[offset] != 0xE8 || targetAt(offset) != base + attachRVA) {
				continue;
			}
			foundAttach = true;
			SKSE::log::info("VR body probe: attach call candidate at RVA {:X} -> {:X}", rebuildRVA + offset, attachRVA);

			const auto first = offset > 64 ? offset - 64 : 0;
			std::string window;
			for (auto pos = first; pos < offset + callSize; ++pos) {
				std::format_to(std::back_inserter(window), "{:02X} ", bytes[pos]);
			}
			SKSE::log::info("VR body probe: bytes from RVA {:X}: {}", rebuildRVA + first, window);
			for (auto pos = first; pos + callSize <= offset; ++pos) {
				if (bytes[pos] != 0xE8) {
					continue;
				}
				const auto target = targetAt(pos);
				if (target >= text.address() && target - text.address() < text.size()) {
					SKSE::log::info("VR body probe: preceding call candidate at RVA {:X} -> {:X}", rebuildRVA + pos, target - base);
				}
			}
		}
		if (!foundAttach) {
			SKSE::log::warn("VR body probe: no direct attach call found in the model rebuild scan range");
		}
	}

	thread_local const void* g_vrProbeBuiltRootSlot = nullptr;

	void VRBodyRootProbe(RE::TESNPC* a_base, RE::NiPointer<RE::NiNode>* a_root, void* a_processData)
	{
		BodyRootBuilderHook(a_base, a_root, a_processData);
		g_vrProbeBuiltRootSlot = a_root;
	}

	void VRBodyAttachProbe(RE::TESNPC* a_base, RE::Actor* a_actor, RE::NiPointer<RE::NiNode>* a_root)
	{
		static std::atomic_bool loggedNPC{ false };
		static std::atomic_bool loggedPlayer{ false };
		static std::atomic_bool loggedPlayerPair{ false };
		const auto actorID = a_actor ? a_actor->GetFormID() : 0;
		const bool isPlayer = actorID == 0x14;
		const bool rootMatched = a_root && a_root == g_vrProbeBuiltRootSlot;
		g_vrProbeBuiltRootSlot = nullptr;
		BodyAttachHook(a_base, a_actor, a_root);
		if (!(isPlayer ? loggedPlayer : loggedNPC).exchange(true)) {
			SKSE::log::info("VR body probe: attach returned for {} actor {:08X}; matching build={}",
				isPlayer ? "player" : "non-player", actorID, rootMatched);
		}
		if (isPlayer && rootMatched && !loggedPlayerPair.exchange(true)) {
			SKSE::log::info("VR body probe: build and attach both returned for player actor {:08X}", actorID);
		}
	}

	void InstallVRBodyProbes()
	{
		const auto& module = REL::Module::get();
		if (module.version() != REL::Version{ 1, 4, 15, 0 }) {
			SKSE::log::warn("VR body probe skipped: unexpected executable version");
			return;
		}

		const auto base = module.base();
		const auto text = module.segment(REL::Segment::textx);
		const auto rootSite = base + 0x65A34B;
		const auto attachSite = base + 0x65A35E;
		const auto rootTarget = base + 0x373740;
		const auto attachTarget = base + 0x373880;
		// Check both calls and the instructions passing the same root slot between them.
		constexpr std::array<std::uint8_t, 24> expected{
			0xE8, 0xF0, 0x93, 0xD1, 0xFF, 0x4C, 0x8D, 0x84, 0x24, 0x88, 0x00, 0x00,
			0x00, 0x48, 0x8B, 0xD6, 0x48, 0x8B, 0xCF, 0xE8, 0x1D, 0x95, 0xD1, 0xFF
		};
		const auto insideText = [&](std::uintptr_t a_address, std::size_t a_size) {
			return a_address >= text.address() && a_size <= text.size() &&
			       a_address - text.address() <= text.size() - a_size;
		};
		if (!insideText(rootSite, expected.size()) || !insideText(rootTarget, 1) || !insideText(attachTarget, 1) ||
			std::memcmp(reinterpret_cast<const void*>(rootSite), expected.data(), expected.size()) != 0) {
			SKSE::log::warn("VR body probe skipped: live code bytes did not match");
			InspectVRBodyCalls();
			return;
		}

		try {
			if (!g_originalFaceBuilder) {
				SKSE::AllocTrampoline(128);
			}
			g_originalBodyRootBuilder = reinterpret_cast<BodyRootBuilder_t>(rootTarget);
			g_originalBodyAttach = reinterpret_cast<BodyAttach_t>(attachTarget);
			auto& trampoline = SKSE::GetTrampoline();
			trampoline.write_call<5>(rootSite, VRBodyRootProbe);
			trampoline.write_call<5>(attachSite, VRBodyAttachProbe);
			g_hooksInstalled.store(g_vrFaceInstalled);
			SKSE::log::info("VR body hooks installed; appearance copying {}", g_vrFaceInstalled ? "ready" : "disabled (face hook unavailable)");
		} catch (const std::exception& error) {
			SKSE::log::error("Could not finish installing VR body probes: {}", error.what());
		}
	}

	[[nodiscard]] bool InstallHooks()
	{
		if (g_hooksInstalled.load()) {
			return true;
		}
		if (REL::Module::get().version() != REL::Version{ 1, 6, 1170, 0 }) {
			SKSE::log::critical("Unsupported runtime {}; this build requires 1.6.1170.0", REL::Module::get().version().string());
			return false;
		}

		const REL::Relocation<std::uintptr_t> faceWrapper{ REL::ID(19743) };
		const REL::Relocation<std::uintptr_t> update3DModel{ REL::ID(39395) };
		const REL::Relocation<std::uintptr_t> faceBuilder{ REL::ID(24740) };
		const REL::Relocation<std::uintptr_t> bodyRootBuilder{ REL::ID(24731) };
		const REL::Relocation<std::uintptr_t> bodyAttach{ REL::ID(24732) };

		std::array hooks{
			HookSpec{ "face builder", faceWrapper.address() + 0x30, faceBuilder.address(), { 0xE8, 0xBB, 0x57, 0x0D, 0x00 } },
			HookSpec{ "body root builder", update3DModel.address() + 0x20B, bodyRootBuilder.address(), { 0xE8, 0x30, 0x8D, 0xCD, 0xFF } },
			HookSpec{ "body attach", update3DModel.address() + 0x21E, bodyAttach.address(), { 0xE8, 0x5D, 0x8E, 0xCD, 0xFF } }
		};
		for (auto& hook : hooks) {
			if (!ValidateHookSite(hook)) {
				SKSE::log::critical("No appearance hooks were written");
				return false;
			}
		}

		try {
			SKSE::AllocTrampoline(128);
			auto& trampoline = SKSE::GetTrampoline();
			g_originalFaceBuilder = reinterpret_cast<FaceBuilder_t>(
				trampoline.write_call<5>(hooks[0].site, FaceBuilderHook));
			g_originalBodyRootBuilder = reinterpret_cast<BodyRootBuilder_t>(
				trampoline.write_call<5>(hooks[1].site, BodyRootBuilderHook));
			g_originalBodyAttach = reinterpret_cast<BodyAttach_t>(
				trampoline.write_call<5>(hooks[2].site, BodyAttachHook));
		} catch (const std::exception& error) {
			SKSE::log::critical("Failed while writing appearance hooks: {}", error.what());
			return false;
		}

		if (!g_originalFaceBuilder || !g_originalBodyRootBuilder || !g_originalBodyAttach) {
			SKSE::log::critical("A trampoline returned a null original target");
			return false;
		}
		g_hooksInstalled.store(true);
		SKSE::log::info("Installed three verified Skyrim 1.6.1170 appearance call wrappers");
		return true;
	}

	void BodyIntegration::QueueMenuRefresh(RE::Actor* actor, OBody::API::IPluginInterfaceVersionIndependent* sender, std::string_view preset)
	{
		// OBody's picker uses its Papyrus interface. Ignore automatic generation and our own refreshes.
		if (!ready || !actor || actor != RE::PlayerCharacter::GetSingleton() || preset.empty() ||
			!sender || sender == api || !sender->owner || std::string_view{ sender->owner } != "_Papyrus") {
			return;
		}
		// Leave OBody's event callback before calling back into its API.
		const auto ticket = ++revision;
		if (!VRDispatch::Queue([this, ticket, name = std::string{ preset }] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				{
					std::scoped_lock lock{ g_stateLock };
					if (ticket != revision || !ready || !StateReadyForHooksLocked(player) || !player->Is3DLoaded()) {
						return;
					}
				}
				// Only the sliders changed. Don't re-enter the donor 3D builders during a menu update.
				SKSE::log::info("Checking OBody menu selection for copied player: {}", name);
				if (Preset(player) != name || ticket != revision || !ready) {
					return;
				}
				SKSE::log::info("Applying OBody morphs to copied player");
				api->ApplyOBodyMorphsToActor(player);
				SKSE::log::info("OBody player morph update returned");
			})) {
			SKSE::log::warn("Could not queue OBody player refresh");
		}
	}

	OperationResult ApplyAppearance(
		RE::Actor* a_sourceActor,
		RE::TESNPC* a_sourceBase,
		float a_sourceEffectiveScale,
		std::optional<OriginalMetrics> a_loadedOriginal = std::nullopt)
	{
		SKSE::log::info("Diagnostic: apply requested (donor={:08X}, live={}, load={}, OBody.dll loaded={}); waiting for state lock",
			a_sourceBase ? a_sourceBase->GetFormID() : 0, a_sourceActor != nullptr, a_loadedOriginal.has_value(), GetModuleHandleA("OBody.dll") != nullptr);
		std::unique_lock lock{ g_stateLock };
		SKSE::log::info("Diagnostic: apply acquired state lock");
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* playerBase = player ? player->GetActorBase() : nullptr;
		auto* sourceRace = a_sourceBase ? a_sourceBase->race : nullptr;
		if (!player || !playerBase || !a_sourceBase || !sourceRace) {
			return { false, "the player or donor base data is unavailable" };
		}
		if (const auto reason = ValidateCompatibility(player, playerBase, a_sourceActor, a_sourceBase, sourceRace, a_sourceEffectiveScale)) {
			return { false, *reason };
		}

		OriginalMetrics original;
		if (a_loadedOriginal) {
			original = *a_loadedOriginal;
		} else if (g_state.active) {
			if (g_state.playerBase != playerBase) {
				return { false, "the player base changed while an appearance copy was active; revert or reload first" };
			}
			original = g_state.original;
		} else {
			original = { player->GetScale(), playerBase->weight };
		}
		if (!IsFiniteInRange(original.effectiveScale, 0.05F, 20.0F) ||
			!IsFiniteInRange(original.weight, 0.0F, 100.0F)) {
			return { false, "the original player scale/weight snapshot is invalid" };
		}

		if (auto* changes = player->GetInventoryChanges(false)) {
			SKSE::log::info("Diagnostic: player worn slot mask={:08X}", changes->GetWornMask());
		} else {
			SKSE::log::info("Diagnostic: player inventory changes unavailable; worn mask unknown");
		}
		SKSE::log::info("Diagnostic: applying donor scale and weight ({} -> {})", playerBase->weight, a_sourceBase->weight);
		if (!SetActorScale(player, a_sourceEffectiveScale / playerBase->GetHeight())) {
			return { false, "the player has no active AI process to update scale" };
		}

		++g_body.revision;
		// OBody persists the current assignment itself, including manual edits.
		const bool copyBody = !a_loadedOriginal && g_body.ready && g_body.api;
		if (copyBody && !original.preset) {
			original.preset = g_body.Preset(player);
			if (original.preset->size() > kMaxPresetLength) {
				original.preset.reset();
			}
		}

		g_state = {
			.active = true,
			.playerBase = playerBase,
			.sourceBase = a_sourceBase,
			.sourceRace = sourceRace,
			.sourceEffectiveScale = a_sourceEffectiveScale,
			.original = original
		};

		playerBase->weight = a_sourceBase->weight;
		SKSE::log::info("Diagnostic: apply calling DoReset3D");
		player->DoReset3D(true);
		SKSE::log::info("Diagnostic: apply DoReset3D returned");
		if (copyBody && original.preset && g_body.ready) {
			const auto preset = g_body.DonorPreset(a_sourceActor, a_sourceBase);
			if (!preset.empty()) {
				g_body.Assign(player, preset);
			}
		}
		const auto transforms = CopySkeletonTransforms(player, sourceRace, a_sourceBase->GetSex());
		if (!transforms.warning.empty()) {
			SKSE::log::warn("Appearance copied, but skeleton transforms were incomplete: {}", transforms.warning);
		}
		if (transforms.truncated) {
			SKSE::log::warn("Donor skeleton traversal reached its {}-node safety limit", kTraversalLimit);
		}

		SKSE::log::info(
			"Applied donor {:08X} ({}) race {:08X}; scale {}, weight {}, skeleton matches 1P={} 3P={}",
			a_sourceBase->GetFormID(),
			FormName(a_sourceBase),
			sourceRace->GetFormID(),
			a_sourceEffectiveScale,
			a_sourceBase->weight,
			transforms.firstPersonMatches,
			transforms.thirdPersonMatches);
		return { true, std::format("copied appearance from {} [{:08X}]", FormName(a_sourceBase), a_sourceBase->GetFormID()) };
	}

	OperationResult RevertAppearance()
	{
		SKSE::log::info("Diagnostic: revert requested; waiting for state lock");
		std::unique_lock lock{ g_stateLock };
		SKSE::log::info("Diagnostic: revert acquired state lock (active={})", g_state.active);
		if (!g_state.active) {
			return { false, "no copied appearance is active" };
		}
		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* playerBase = g_state.playerBase;
		if (!player || !playerBase) {
			g_state = {};
			return { false, "the player is unavailable; state was cleared without a 3D refresh" };
		}
		if (player->IsOnMount()) {
			return { false, "dismount before reverting appearance" };
		}
		const auto original = g_state.original;
		const auto height = playerBase->GetHeight();
		if (!IsFiniteInRange(height, 0.05F, 20.0F)) {
			return { false, "the player base height is invalid; state was left active" };
		}

		if (!SetActorScale(player, original.effectiveScale / height)) {
			return { false, "the player has no active AI process to restore scale" };
		}

		++g_body.revision;
		g_state = {};  // Disable donor hooks before rebuilding the normal player.
		playerBase->weight = original.weight;
		SKSE::log::info("Diagnostic: revert calling DoReset3D");
		player->DoReset3D(true);
		SKSE::log::info("Diagnostic: revert DoReset3D returned");
		if (original.preset && g_body.ready && g_body.api) {
			g_body.Assign(player, *original.preset);
		}

		SKSE::log::info("Reverted copied appearance; restored scale {} and weight {}", original.effectiveScale, original.weight);
		return { true, "restored the player's original appearance, scale, and weight" };
	}

	void RestoreFieldsAndClearStateForTransition()
	{
		std::unique_lock lock{ g_stateLock };
		VRDispatch::Cancel();
		if (g_state.active && g_state.playerBase) {
			g_state.playerBase->weight = g_state.original.weight;
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				const auto height = g_state.playerBase->GetHeight();
				if (IsFiniteInRange(height, 0.05F, 20.0F) && IsFiniteInRange(g_state.original.effectiveScale, 0.05F, 20.0F)) {
					(void)SetActorScale(player, g_state.original.effectiveScale / height);
				}
			}
		}
		g_state = {};
		g_pending = {};
	}

	void PrintStatus()
	{
		std::scoped_lock lock{ g_stateLock };
		ConsolePrint(
			"Mirrorborn {}: hooks={}, command={}, active={}",
			kPluginVersion,
			g_hooksInstalled.load() ? "ready" : "disabled",
			g_commandRegistered.load() ? "ready" : "unavailable",
			g_state.active ? "yes" : "no");
		if (g_state.active) {
			ConsolePrint(
				"Donor: {} [{:08X}], race [{:08X}], effective scale {:.3f}",
				FormName(g_state.sourceBase),
				g_state.sourceBase ? g_state.sourceBase->GetFormID() : 0,
				g_state.sourceRace ? g_state.sourceRace->GetFormID() : 0,
				g_state.sourceEffectiveScale);
		}
	}

	void QueueCopy(RE::Actor* a_actor)
	{
		if (!a_actor) {
			ConsolePrint("Mirrorborn: select an NPC in the console first.");
			return;
		}
		const RE::ActorHandle handle = a_actor->GetHandle();
		if (!handle) {
			ConsolePrint("Mirrorborn: the selected actor has no valid reference handle.");
			return;
		}
		if (!VRDispatch::Queue([handle]() {
				auto source = handle.get();
				if (!source) {
					ConsolePrint("Mirrorborn: the selected actor was unloaded before the copy task ran.");
					return;
				}
				if (source.get() == RE::PlayerCharacter::GetSingleton()) {
					const auto result = RevertAppearance();
					ConsolePrint("Mirrorborn: {}", result.message);
					return;
				}
				auto* sourceBase = source->GetActorBase();
				const auto result = ApplyAppearance(source.get(), sourceBase, source->GetScale());
				ConsolePrint("Mirrorborn: {}", result.message);
			})) {
			ConsolePrint("Mirrorborn: appearance scheduling is unavailable; see Mirrorborn.log.");
		}
	}

	void QueueRevert()
	{
		if (!VRDispatch::Queue([]() {
				const auto result = RevertAppearance();
				ConsolePrint("Mirrorborn: {}", result.message);
			})) {
			ConsolePrint("Mirrorborn: appearance scheduling is unavailable; see Mirrorborn.log.");
		}
	}

	struct MCMDonor
	{
		RE::ActorHandle actor;
		std::string name;
		std::string reason;
		float distanceSquared;
		RE::FormID baseID{ 0 };
		std::string plugin{};
		bool exactMatch{ false };
	};

	constexpr float kMCMRadius = 2000.0F;
	std::mutex g_mcmLock;
	std::vector<MCMDonor> g_mcmDonors;
	bool g_mcmReady = false;
	constexpr std::size_t kRecentPresetLimit = 10;
	constexpr std::uint32_t kRecentPresetRecord = 0x4D524248;  // MRBH
	constexpr std::uint32_t kRecentPresetVersion = 1;
	std::vector<RE::FormID> g_recentPresets;

	void RememberPreset(RE::FormID a_id)
	{
		if (a_id == 0) {
			return;
		}
		std::scoped_lock lock{ g_mcmLock };
		std::erase(g_recentPresets, a_id);
		g_recentPresets.insert(g_recentPresets.begin(), a_id);
		if (g_recentPresets.size() > kRecentPresetLimit) {
			g_recentPresets.pop_back();
		}
	}

	void ClearMCMHistory()
	{
		std::scoped_lock lock{ g_mcmLock };
		g_recentPresets.clear();
		g_mcmDonors.clear();
		g_mcmReady = false;
	}

	std::string MCMActorName(RE::Actor& a_actor)
	{
		if (const auto* name = a_actor.GetDisplayFullName(); name && *name) {
			return name;
		}
		if (const auto* base = a_actor.GetActorBase()) {
			if (const auto* name = base->GetName(); name && *name) {
				return name;
			}
		}
		return "Unnamed character";
	}

	bool IsNearbyMCMActor(RE::PlayerCharacter* a_player, RE::Actor* a_actor)
	{
		if (!a_player || !a_actor || a_actor == a_player || !a_actor->Is3DLoaded() || a_actor->IsDisabled() || a_actor->IsDead()) {
			return false;
		}
		return (a_player->GetPosition() - a_actor->GetPosition()).SqrLength() <= kMCMRadius * kMCMRadius;
	}

	std::string FoldMCMName(std::string_view a_name)
	{
		std::string result{ a_name };
		std::ranges::transform(result, result.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
		return result;
	}

	void QueueMCMDonors(std::string a_query, bool a_recent = false)
	{
		{
			std::scoped_lock lock{ g_mcmLock };
			g_mcmReady = false;
			g_mcmDonors.clear();
		}
		auto* tasks = SKSE::GetTaskInterface();
		if (!tasks) {
			return;
		}
		tasks->AddTask([query = std::move(a_query), a_recent] {
			std::vector<MCMDonor> donors;
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (player && a_recent) {
				std::vector<RE::FormID> recent;
				{
					std::scoped_lock lock{ g_mcmLock };
					recent = g_recentPresets;
				}
				for (const auto id : recent) {
					if (auto* base = RE::TESForm::LookupByID<RE::TESNPC>(id)) {
						const auto reason = ValidateCompatibility(player, player->GetActorBase(), nullptr, base, base->race, base->GetHeight());
						const auto* file = base->GetFile(0);
						const auto* name = base->GetName();
						donors.push_back({ {}, name && *name ? name : "Unnamed character", reason.value_or(""),
							0.0F, id, file ? std::string{ file->GetFilename() } : std::string{} });
					}
				}
			} else if (player && !query.empty()) {
				if (auto* data = RE::TESDataHandler::GetSingleton()) {
					auto* playerBase = player->GetActorBase();
					for (auto* base : data->GetFormArray<RE::TESNPC>()) {
						if (!base || base == playerBase || base->IsPlayer() || base->IsDeleted() || base->IsDynamicForm()) {
							continue;
						}
						const auto* name = base->GetName();
						if (!name || !*name) {
							continue;
						}
						const auto folded = FoldMCMName(name);
						if (!folded.contains(query)) {
							continue;
						}
						const auto reason = ValidateCompatibility(player, playerBase, nullptr, base, base->race, base->GetHeight());
						const auto* file = base->GetFile(0);
						donors.push_back({ {}, name, reason.value_or(""), 0.0F, base->GetFormID(),
							file ? std::string{ file->GetFilename() } : std::string{}, folded == query });
					}
				}
			} else if (auto* processLists = RE::ProcessLists::GetSingleton(); !a_recent && player && processLists) {
				const auto position = player->GetPosition();
				for (const auto& handle : processLists->highActorHandles) {
					const auto actor = handle.get();
					if (!IsNearbyMCMActor(player, actor.get())) {
						continue;
					}
					auto* base = actor->GetActorBase();
					auto reason = ValidateCompatibility(player, player->GetActorBase(), actor.get(), base, base ? base->race : nullptr, actor->GetScale());
					donors.push_back({ handle, MCMActorName(*actor), reason.value_or(""),
						(position - actor->GetPosition()).SqrLength() });
				}
			}
			if (!a_recent) {
				std::ranges::sort(donors, [&](const auto& a, const auto& b) {
					if (a.reason.empty() != b.reason.empty()) {
						return a.reason.empty();
					}
					if (query.empty()) {
						return a.distanceSquared < b.distanceSquared;
					}
					if (a.exactMatch != b.exactMatch) {
						return a.exactMatch;
					}
					return std::tie(a.name, a.plugin, a.baseID) < std::tie(b.name, b.plugin, b.baseID);
				});
			}
			if (donors.size() > 40) {
				donors.resize(40);
			}
			std::scoped_lock lock{ g_mcmLock };
			g_mcmDonors = std::move(donors);
			g_mcmReady = true;
		});
	}

	void RefreshMCMDonors(RE::StaticFunctionTag*)
	{
		QueueMCMDonors({});
	}

	void RefreshMCMRecent(RE::StaticFunctionTag*)
	{
		QueueMCMDonors({}, true);
	}

	void SearchMCMDonors(RE::StaticFunctionTag*, std::string a_query)
	{
		const auto first = a_query.find_first_not_of(" \t");
		const auto last = a_query.find_last_not_of(" \t");
		if (first == std::string::npos || last - first < 1) {
			std::scoped_lock lock{ g_mcmLock };
			g_mcmDonors.clear();
			g_mcmReady = true;
			return;
		}
		QueueMCMDonors(FoldMCMName(std::string_view{ a_query }.substr(first, last - first + 1)));
	}

	std::int32_t MCMDonorCount(RE::StaticFunctionTag*)
	{
		std::scoped_lock lock{ g_mcmLock };
		return g_mcmReady ? static_cast<std::int32_t>(g_mcmDonors.size()) : -1;
	}

	std::string MCMDonorName(RE::StaticFunctionTag*, std::uint32_t a_index)
	{
		std::scoped_lock lock{ g_mcmLock };
		return a_index < g_mcmDonors.size() ? g_mcmDonors[a_index].name : "";
	}

	std::string MCMDonorReason(RE::StaticFunctionTag*, std::uint32_t a_index)
	{
		std::scoped_lock lock{ g_mcmLock };
		return a_index < g_mcmDonors.size() ? g_mcmDonors[a_index].reason : "Unavailable";
	}

	std::string MCMDonorPlugin(RE::StaticFunctionTag*, std::uint32_t a_index)
	{
		std::scoped_lock lock{ g_mcmLock };
		return a_index < g_mcmDonors.size() ? g_mcmDonors[a_index].plugin : "";
	}

	bool MCMHasCopy(RE::StaticFunctionTag*)
	{
		std::scoped_lock lock{ g_stateLock };
		return g_state.active;
	}

	bool MCMSelectDonor(RE::StaticFunctionTag*, std::uint32_t a_index)
	{
		RE::ActorHandle handle;
		RE::FormID baseID = 0;
		{
			std::scoped_lock lock{ g_mcmLock };
			if (a_index >= g_mcmDonors.size() || !g_mcmDonors[a_index].reason.empty()) {
				return false;
			}
			handle = g_mcmDonors[a_index].actor;
			baseID = g_mcmDonors[a_index].baseID;
		}
		return VRDispatch::Queue([handle, baseID] {
			if (baseID != 0) {
				auto* base = RE::TESForm::LookupByID<RE::TESNPC>(baseID);
				if (!base) {
					ConsolePrint("Mirrorborn: the selected NPC record is unavailable.");
					return;
				}
				const auto result = ApplyAppearance(nullptr, base, base->GetHeight());
				ConsolePrint("Mirrorborn: {}", result.message);
				if (result.success) {
					RememberPreset(baseID);
					const auto notification = std::format("Mirrorborn: Copied {}'s appearance", FormName(base));
					RE::DebugNotification(notification.c_str());
				}
				return;
			}
			const auto actor = handle.get();
			if (!IsNearbyMCMActor(RE::PlayerCharacter::GetSingleton(), actor.get())) {
				ConsolePrint("Mirrorborn: the selected NPC is no longer nearby.");
				return;
			}
			const auto name = MCMActorName(*actor);
			auto* base = actor->GetActorBase();
			const auto result = ApplyAppearance(actor.get(), base, actor->GetScale());
			ConsolePrint("Mirrorborn: {}", result.message);
			if (result.success) {
				RememberPreset(base->GetFormID());
				const auto notification = std::format("Mirrorborn: Copied {}'s appearance", name);
				RE::DebugNotification(notification.c_str());
			}
		});
	}

	void MCMRevert(RE::StaticFunctionTag*)
	{
		QueueRevert();
	}

	bool MCMIsVR(RE::StaticFunctionTag*)
	{
		return REL::Module::IsVR();
	}

	bool RegisterMCMPapyrus(RE::BSScript::IVirtualMachine* a_vm)
	{
		constexpr auto script = "MirrorbornNative";
		a_vm->RegisterFunction("IsVR", script, MCMIsVR);
		a_vm->RegisterFunction("RefreshDonors", script, RefreshMCMDonors);
		a_vm->RegisterFunction("SearchDonors", script, SearchMCMDonors);
		a_vm->RegisterFunction("RefreshRecent", script, RefreshMCMRecent);
		a_vm->RegisterFunction("DonorPlugin", script, MCMDonorPlugin);
		a_vm->RegisterFunction("DonorCount", script, MCMDonorCount);
		a_vm->RegisterFunction("DonorName", script, MCMDonorName);
		a_vm->RegisterFunction("DonorReason", script, MCMDonorReason);
		a_vm->RegisterFunction("HasCopy", script, MCMHasCopy);
		a_vm->RegisterFunction("SelectDonor", script, MCMSelectDonor);
		a_vm->RegisterFunction("Revert", script, MCMRevert);
		return true;
	}

	bool CopyCommand(RE::TESObjectREFR* a_ref, const char* a_argument)
	{
		if (!NormalizeArgument(a_argument).empty()) {
			ConsolePrint("Mirrorborn: usage: skee copy");
			return true;
		}

		RE::NiPointer<RE::TESObjectREFR> selected;
		if (a_ref) {
			selected.reset(a_ref);
		} else {
			selected = RE::Console::GetSelectedRef();
		}
		auto* actor = selected ? selected->As<RE::Actor>() : nullptr;
		if (!actor) {
			ConsolePrint("Mirrorborn: select an NPC in the console first.");
			return true;
		}
		QueueCopy(actor);
		return true;
	}

	bool RevertCommand(RE::TESObjectREFR*, const char* a_argument)
	{
		if (!NormalizeArgument(a_argument).empty()) {
			ConsolePrint("Mirrorborn: usage: skee revert");
			return true;
		}
		QueueRevert();
		return true;
	}

	bool StatusCommand(RE::TESObjectREFR*, const char* a_argument)
	{
		if (!NormalizeArgument(a_argument).empty()) {
			ConsolePrint("Mirrorborn: usage: skee status");
			return true;
		}
		PrintStatus();
		return true;
	}

	[[nodiscard]] bool TryRegisterRaceMenuCommand()
	{
		if (g_commandRegistered.load()) {
			return true;
		}
		auto* messaging = SKSE::GetMessagingInterface();
		if (!messaging) {
			return false;
		}
		SKEE::InterfaceExchangeMessage exchange;
		if (!messaging->Dispatch(
				SKEE::InterfaceExchangeMessage::kMessage_ExchangeInterface,
				std::addressof(exchange),
				sizeof(exchange),
				"skee") ||
			!exchange.interfaceMap) {
			SKSE::log::warn("RaceMenu/SKEE interface exchange was unavailable");
			return false;
		}
		auto* command = static_cast<SKEE::ICommandInterface*>(exchange.interfaceMap->QueryInterface("Command"));
		if (!command) {
			SKSE::log::warn("RaceMenu did not expose its Command interface");
			return false;
		}
		const bool copyRegistered = command->RegisterCommand(
			"copy", "Copy the selected NPC's appearance to the player", CopyCommand);
		const bool revertRegistered = command->RegisterCommand(
			"revert", "Restore the player's pre-copy appearance", RevertCommand);
		const bool statusRegistered = command->RegisterCommand(
			"status", "Show Mirrorborn's hook and active-copy state", StatusCommand);
		if (!copyRegistered || !revertRegistered || !statusRegistered) {
			SKSE::log::error(
				"RaceMenu rejected a command registration (copy={}, revert={}, status={})",
				copyRegistered,
				revertRegistered,
				statusRegistered);
			return false;
		}
		g_commandRegistered.store(true);
		SKSE::log::info("Registered RaceMenu console commands: skee copy, skee revert, skee status");
		return true;
	}

	void SaveCallback(SKSE::SerializationInterface* a_intfc)
	{
		{
			std::scoped_lock lock{ g_mcmLock };
			if (!g_recentPresets.empty()) {
				std::array<RE::FormID, kRecentPresetLimit> record{};
				std::ranges::copy(g_recentPresets, record.begin());
				if (!a_intfc->WriteRecord(kRecentPresetRecord, kRecentPresetVersion, record)) {
					SKSE::log::error("Failed to serialize recent presets");
				}
			}
		}
		std::scoped_lock lock{ g_stateLock };
		SKSE::log::info("Diagnostic: save appearance state (active={}, donor available={})", g_state.active, g_state.sourceBase && g_state.sourceRace);
		if (!g_state.active || !g_state.sourceBase || !g_state.sourceRace) {
			return;
		}
		const SerializedAppearanceV4 record{
			.sourceBaseID = g_state.sourceBase->GetFormID(),
			.sourceRaceID = g_state.sourceRace->GetFormID(),
			.sourceEffectiveScale = g_state.sourceEffectiveScale,
			.originalEffectiveScale = g_state.original.effectiveScale,
			.originalWeight = g_state.original.weight
		};
		if (!a_intfc->WriteRecord(kAppearanceRecord, kAppearanceVersion, record)) {
			SKSE::log::error("Failed to serialize the active appearance copy");
			return;
		}
		if (const auto& preset = g_state.original.preset; preset &&
			!a_intfc->WriteRecord(kBodyRecord, 1, preset->c_str(), static_cast<std::uint32_t>(preset->size() + 1))) {
			SKSE::log::error("Failed to save original OBody assignment");
		}
	}

	void SkipRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_length)
	{
		std::array<std::byte, 256> discard{};
		std::uint32_t remaining = a_length;
		while (remaining > 0) {
			const auto request = std::min<std::uint32_t>(remaining, static_cast<std::uint32_t>(discard.size()));
			const auto read = a_intfc->ReadRecordData(discard.data(), request);
			if (read == 0) {
				break;
			}
			remaining -= std::min(remaining, read);
		}
	}

	void ReadMCMHistoryRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version,
		std::uint32_t a_length, std::vector<RE::FormID>& a_recent)
	{
		std::array<RE::FormID, kRecentPresetLimit> record{};
		if (a_version != kRecentPresetVersion || a_length != sizeof(record)) {
			SkipRecord(a_intfc, a_length);
			return;
		}
		if (a_intfc->ReadRecordData(record) != sizeof(record)) {
			return;
		}
		a_recent.clear();
		for (const auto id : record) {
			RE::FormID resolved = 0;
			if (id && a_intfc->ResolveFormID(id, resolved) && resolved && !std::ranges::contains(a_recent, resolved)) {
				a_recent.push_back(resolved);
			}
		}
	}

	void LoadCallback(SKSE::SerializationInterface* a_intfc)
	{
		const bool isVR = REL::Module::IsVR();
		std::vector<RE::FormID> recent;
		PendingState loaded;
		std::optional<std::string> originalPreset;
		std::uint32_t type = 0;
		std::uint32_t version = 0;
		std::uint32_t length = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type == kBodyRecord && version == 1 && length && length <= kMaxPresetLength + 1) {
				std::string preset(length, '\0');
				if (a_intfc->ReadRecordData(preset.data(), length) == length && preset.find('\0') == length - 1) {
					preset.pop_back();
					originalPreset = std::move(preset);
				}
				continue;
			}
			if (type == kRecentPresetRecord) {
				ReadMCMHistoryRecord(a_intfc, version, length, recent);
				continue;
			}
			if (type != kAppearanceRecord) {
				SkipRecord(a_intfc, length);
				continue;
			}

			SerializedAppearanceV4 data;
			RE::FormID legacyOriginalRaceID = 0;
			if ((version == 1 || version == 2 || version == 4) && length == sizeof(SerializedAppearanceV4)) {
				if (a_intfc->ReadRecordData(data) != sizeof(data)) {
					SKSE::log::error("Appearance serialization record was truncated");
					continue;
				}
			} else if (!isVR && version == 3 && length == sizeof(SerializedAppearanceV3)) {
				SerializedAppearanceV3 oldData;
				if (a_intfc->ReadRecordData(oldData) != sizeof(oldData)) {
					SKSE::log::error("Version 3 appearance serialization record was truncated");
					continue;
				}
				data = {
					.sourceBaseID = oldData.sourceBaseID,
					.sourceRaceID = oldData.sourceRaceID,
					.sourceEffectiveScale = oldData.sourceEffectiveScale,
					.originalEffectiveScale = oldData.originalEffectiveScale,
					.originalWeight = oldData.originalWeight
				};
				legacyOriginalRaceID = oldData.originalPlayerRaceID;
			} else {
				SKSE::log::warn("Skipping unsupported appearance record version {} ({} bytes)", version, length);
				SkipRecord(a_intfc, length);
				continue;
			}

			RE::FormID sourceBaseID = 0;
			RE::FormID sourceRaceID = 0;
			if (!data.sourceBaseID || !data.sourceRaceID ||
				!a_intfc->ResolveFormID(data.sourceBaseID, sourceBaseID) ||
				!a_intfc->ResolveFormID(data.sourceRaceID, sourceRaceID)) {
				SKSE::log::warn("Saved appearance donor forms could not be resolved");
				continue;
			}
			auto* sourceBase = RE::TESForm::LookupByID<RE::TESNPC>(sourceBaseID);
			auto* sourceRace = RE::TESForm::LookupByID<RE::TESRace>(sourceRaceID);
			if (!sourceBase || !sourceRace || sourceBase->race != sourceRace || sourceBase->IsDynamicForm() || sourceRace->IsDynamicForm() ||
				!IsFiniteInRange(data.sourceEffectiveScale, 0.05F, 20.0F) ||
				!IsFiniteInRange(data.originalEffectiveScale, 0.05F, 20.0F) ||
				!IsFiniteInRange(data.originalWeight, 0.0F, 100.0F)) {
				SKSE::log::warn("Saved appearance data failed structural validation");
				continue;
			}

			RE::TESRace* legacyOriginalRace = nullptr;
			if (legacyOriginalRaceID != 0) {
				RE::FormID resolvedOriginalRace = 0;
				if (!a_intfc->ResolveFormID(legacyOriginalRaceID, resolvedOriginalRace) ||
					!(legacyOriginalRace = RE::TESForm::LookupByID<RE::TESRace>(resolvedOriginalRace))) {
					SKSE::log::warn("Version 3 original player race could not be resolved; rejecting migration record");
					continue;
				}
			}

			loaded = {
				.present = true,
				.sourceBase = sourceBase,
				.sourceRace = sourceRace,
				.legacyOriginalRace = legacyOriginalRace,
				.sourceEffectiveScale = data.sourceEffectiveScale,
				.original = { data.originalEffectiveScale, data.originalWeight }
			};
		}

		{
			std::scoped_lock lock{ g_mcmLock };
			g_recentPresets = std::move(recent);
			g_mcmDonors.clear();
			g_mcmReady = false;
		}
		std::scoped_lock lock{ g_stateLock };
		loaded.original.preset = std::move(originalPreset);
		g_pending = loaded;
		SKSE::log::info("Diagnostic: load finished reading records (active appearance found={})", loaded.present);
		if (loaded.present) {
			SKSE::log::info("Loaded pending appearance donor {:08X}; reapply deferred until PostLoadGame", loaded.sourceBase->GetFormID());
		}
	}

	void RevertCallback(SKSE::SerializationInterface*)
	{
		ClearMCMHistory();
		RestoreFieldsAndClearStateForTransition();
	}

	void ReapplyPendingAppearance()
	{
		PendingState pending;
		{
			std::scoped_lock lock{ g_stateLock };
			pending = g_pending;
			g_pending = {};
		}
		SKSE::log::info("Diagnostic: pending appearance reapply task (present={})", pending.present);
		if (!pending.present) {
			return;
		}
		if (REL::Module::IsVR() && !g_hooksInstalled.load()) {
			SKSE::log::warn("Skipping saved VR appearance: appearance hooks are disabled");
			return;
		}

		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* playerBase = player ? player->GetActorBase() : nullptr;
		if (playerBase && pending.legacyOriginalRace && playerBase->race == pending.sourceRace) {
			playerBase->race = pending.legacyOriginalRace;
			SKSE::log::info("Migrated version 3 save state by restoring original player race {:08X}", pending.legacyOriginalRace->GetFormID());
		}
		const auto result = ApplyAppearance(nullptr, pending.sourceBase, pending.sourceEffectiveScale, pending.original);
		if (!result.success) {
			SKSE::log::error("Could not reapply saved appearance: {}", result.message);
		} else if (REL::Module::IsVR()) {
			SKSE::log::info("Restored saved VR appearance: {}", result.message);
		}
	}

	void QueuePendingReapply()
	{
		if (!VRDispatch::Queue(ReapplyPendingAppearance)) {
			SKSE::log::error("Cannot queue saved appearance reapply: scheduler unavailable");
		}
	}

	void OnSKSEMessage(SKSE::MessagingInterface::Message* a_message)
	{
		if (!a_message) {
			return;
		}
		switch (a_message->type) {
		case SKSE::MessagingInterface::kPostPostLoad:
			g_body.Request();
			if (!REL::Module::IsVR()) {
				(void)TryRegisterRaceMenuCommand();
			}
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			if (REL::Module::IsVR()) {
				InstallVRFaceProbe();
				InstallVRBodyProbes();
				if (VRDispatch::Install(g_skseVersion, g_stateLock) && g_body.api) {
					VRDispatch::InstallOBodyBridge();
				}
			} else {
				(void)InstallHooks();
				(void)TryRegisterRaceMenuCommand();
			}
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			RestoreFieldsAndClearStateForTransition();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			// Also invalidate requests submitted during loading, before consuming this save's state.
			{
				std::scoped_lock lock{ g_stateLock };
				VRDispatch::Cancel();
			}
			QueuePendingReapply();
			break;
		default:
			break;
		}
	}
}

SKSEPluginInfo(
	.Version = "1.0.0.0"_v,
	.Name = "Mirrorborn",
	.Author = "Mirrorborn project",
	.StructCompatibility = SKSE::StructCompatibility::Dependent,
	.RuntimeCompatibility = { REL::Version{ 1, 6, 1170, 0 }, REL::Version{ 1, 4, 15, 1 } })

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	if (!a_skse || a_skse->IsEditor()) {
		return false;
	}
	const auto runtime = a_skse->RuntimeVersion();
	const bool is_ae = runtime == REL::Version{ 1, 6, 1170, 0 };
	const bool is_vr = runtime == REL::Version{ 1, 4, 15, 1 };
	if (!is_ae && !is_vr) {
		OutputDebugStringA("Mirrorborn supports only Skyrim AE 1.6.1170.0 and SKSEVR runtime 1.4.15.1\n");
		return false;
	}
	try {
		CCA::InitializeLogger();
	} catch (const std::exception& e) {
		OutputDebugStringA(e.what());
		OutputDebugStringA("\n");
	}
	if (is_vr) {
		constexpr auto kVRAddressLibrary = "Data/SKSE/Plugins/version-1-4-15-0.csv";
		std::error_code ec;
		if (!std::filesystem::is_regular_file(kVRAddressLibrary, ec)) {
			const auto message = std::format(
				"Mirrorborn VR requires VR Address Library at {} ({})",
				kVRAddressLibrary,
				ec ? ec.message() : "not a regular file");
			SKSE::log::critical("{}", message);
			OutputDebugStringA(message.c_str());
			OutputDebugStringA("\n");
			return false;
		}
	}
	SKSE::Init(a_skse);
	CCA::g_skseVersion = a_skse->SKSEVersion();
	const auto* serialization = SKSE::GetSerializationInterface();
	const auto* messaging = SKSE::GetMessagingInterface();
	const auto* tasks = SKSE::GetTaskInterface();
	if (!serialization || !messaging || !tasks) {
		SKSE::log::critical("A required SKSE interface is unavailable");
		return false;
	}

	const auto* papyrus = SKSE::GetPapyrusInterface();
	if (!papyrus || !papyrus->Register(CCA::RegisterMCMPapyrus)) {
		SKSE::log::error("Could not register Mirrorborn's MCM functions");
	}

	serialization->SetUniqueID(CCA::kSerializationID);
	serialization->SetSaveCallback(CCA::SaveCallback);
	serialization->SetLoadCallback(CCA::LoadCallback);
	serialization->SetRevertCallback(CCA::RevertCallback);
	if (!messaging->RegisterListener("SKSE", CCA::OnSKSEMessage)) {
		SKSE::log::critical("Could not register the SKSE lifecycle listener");
		return false;
	}

	SKSE::log::info(
		"Mirrorborn {} loaded; runtime {}, SKSE {:08X}",
		CCA::kPluginVersion,
		a_skse->RuntimeVersion().string(),
		a_skse->SKSEVersion());
	return true;
}
