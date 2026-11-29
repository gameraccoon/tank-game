#include "EngineCommon/precomp.h"

#ifndef DISABLE_SDL

#include "GameLogic/Game/ApplicationData.h"
#include "GameLogic/Game/GraphicalClient.h"

GraphicalClient::GraphicalClient(ApplicationData& applicationData, const int instanceIndex)
	: game(&applicationData.engine.value(), applicationData.resourceManager, applicationData.threadPool, instanceIndex)
	, engine(applicationData.engine.value())
{
}

void GraphicalClient::run(const ArgumentsParser& arguments, const RenderAccessorGameRef& renderAccessorGameRef, std::function<void()>&& afterFrameFn)
{
	game.preStart(arguments, renderAccessorGameRef);
	game.initResources();
	engine.start(std::move(afterFrameFn)); // this call waits until the game is being shut down
	game.onGameShutdown();
}

#endif // !DISABLE_SDL
