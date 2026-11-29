#include "EngineCommon/precomp.h"

#include "GameLogic/Systems/ImguiSystem.h"

#ifdef IMGUI_ENABLED
#ifndef DISABLE_SDL

#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>
#include <imgui.h>
#include <SDL3/SDL.h>

#include "EngineCommon/Types/TemplateHelpers.h"

#include "GameData/Components/ImguiComponent.generated.h"
#include "GameData/Components/RenderAccessorComponent.generated.h"
#include "GameData/Components/TimeComponent.generated.h"
#include "GameData/GameData.h"
#include "GameData/WorldLayer.h"

#include "HAL/Base/Engine.h"

#include "GameUtils/SharedManagers/WorldHolder.h"

#include "EngineLogic/Render/RenderAccessor.h"

#include "GameLogic/Imgui/ImguiDebugData.h"

ImguiSystem::ImguiSystem(
	ImguiDebugData& debugData,
	HAL::Engine& engine
) noexcept
	: mEngine(engine)
	, mDebugData(debugData)
	, mHasPreviousFrameProcessedOnRenderThread(std::make_shared<bool>(true))
{
}

void ImguiSystem::update()
{
	SCOPED_PROFILER("ImguiSystem::update");

	GameData& gameData = mDebugData.worldHolder.getGameData();

	// check if we need to render imgui
	const ImguiComponent* imgui = gameData.getGameComponents().getOrAddComponent<ImguiComponent>();

	if (!imgui->getIsImguiVisible())
	{
		return;
	}

	auto [renderAccessorCmp] = gameData.getGameComponents().getComponents<RenderAccessorComponent>();
	if (renderAccessorCmp == nullptr || !renderAccessorCmp->getAccessor().has_value())
	{
		return;
	}

	{
		std::unique_lock lock(mRenderDataMutex);

		// throttle the update until the previous frame has been processed
		while (!*mHasPreviousFrameProcessedOnRenderThread)
		{
			mRenderDataMutex.unlock();
			std::this_thread::yield();
			mRenderDataMutex.lock();
		}

		const auto [time] = mDebugData.worldHolder.getDynamicWorldLayer().getWorldComponents().getComponents<const TimeComponent>();
		mDebugData.time = *time->getValue();

		for (SDL_Event& sdlEvent : mEngine.getLastFrameEvents())
		{
			ImGui_ImplSDL3_ProcessEvent(&sdlEvent);
		}

		// start the imgui frame
		ImGui_ImplSDLRenderer3_NewFrame();
		ImGui_ImplSDL3_NewFrame();
		ImGui::NewFrame();

		// update the window hierarchy
		mImguiMainMenu.update(mDebugData);

		// prepare data for rendering to the viewport
		ImGui::Render();
	}

	// schedule rendering on the render thread
	RenderAccessorGameRef renderAccessor = *renderAccessorCmp->getAccessor();
	std::unique_ptr<RenderData> renderData = std::make_unique<RenderData>();
	CustomRenderFunction& syncData = TemplateHelpers::EmplaceVariant<CustomRenderFunction>(renderData->layers);
	syncData.renderThreadFn = [&mutex = mRenderDataMutex, previousFrameProcessed = mHasPreviousFrameProcessedOnRenderThread, renderer = mEngine.getRawRenderer()] {
		std::lock_guard l(mutex);
		ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
		*previousFrameProcessed = true;
	};
	renderAccessor.submitData(std::move(renderData));
}

void ImguiSystem::init()
{
	SCOPED_PROFILER("ImguiSystem::initResources");

	// Setup Dear ImGui context
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();

	//ImGuiIO& io = ImGui::GetIO();
	//io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; // Enable Keyboard Controls
	//io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad; // Enable Gamepad Controls

	// Setup Dear ImGui style
	ImGui::StyleColorsDark();

	// Setup Platform/Renderer bindings
	SDL_Renderer* renderer = mEngine.getRawRenderer();
	ImGui_ImplSDL3_InitForSDLRenderer(mEngine.getRawWindow(), renderer);
	ImGui_ImplSDLRenderer3_Init(renderer);
}

void ImguiSystem::shutdown()
{
	SCOPED_PROFILER("ImguiSystem::shutdown");
	ImGui_ImplSDLRenderer3_Shutdown();
	ImGui_ImplSDL3_Shutdown();
	ImGui::DestroyContext();
}

#endif // !DISABLE_SDL
#endif // IMGUI_ENABLED
