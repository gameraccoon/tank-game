#pragma once

#include "EngineCommon/Types/TemplateAliases.h"

#include "EngineData/Network/ConnectionId.h"

#include "GameData/Network/GameplayCommand.h"

#include "HAL/Network/ConnectionManager.h"

class WorldLayer;
class GameStateRewinder;
class NetworkIdComponent;
class TransformComponent;
class FrameTimeCorrector;

namespace Network::ServerClient
{
	HAL::Network::Message CreateFrameStateMessage(WorldLayer& world, const TupleVector<const TransformComponent*, const NetworkIdComponent*>& components, const GameplayCommandHistoryRecord& commandList, ConnectionId connectionId, u32 updateIdx, u32 lastKnownPlayerInputUpdateIdx, s32 indexShift);
	void ApplyFrameStateMessage(GameStateRewinder& stateRewinder, FrameTimeCorrector& frameTimeCorrector, std::span<const std::byte> messagePayload);
} // namespace Network::ServerClient
