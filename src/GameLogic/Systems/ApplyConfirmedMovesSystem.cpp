#include "EngineCommon/precomp.h"

#include "GameLogic/Systems/ApplyConfirmedMovesSystem.h"

#include "GameData/Components/NetworkIdComponent.generated.h"
#include "GameData/Components/TimeComponent.generated.h"
#include "GameData/Components/TransformComponent.generated.h"
#include "GameData/Network/EntityMoveData.h"
#include "GameData/WorldLayer.h"

#include "GameUtils/Network/GameStateRewinder.h"
#include "GameUtils/SharedManagers/WorldHolder.h"

ApplyConfirmedMovesSystem::ApplyConfirmedMovesSystem(WorldHolder& worldHolder, GameStateRewinder& gameStateRewinder) noexcept
	: mWorldHolder(worldHolder)
	, mGameStateRewinder(gameStateRewinder)
{
}

void ApplyConfirmedMovesSystem::update()
{
	SCOPED_PROFILER("ApplyConfirmedMovesSystem::update");
	WorldLayer& world = mWorldHolder.getDynamicWorldLayer();

	const auto [time] = world.getWorldComponents().getComponents<const TimeComponent>();
	const u32 currentUpdateIndex = time->getValue()->lastFixedUpdateIndex;

	const std::vector<EntityMoveData> authoritativeMovementData = mGameStateRewinder.getMovesForUpdate(currentUpdateIndex);

	if (authoritativeMovementData.empty())
	{
		return;
	}

	// apply all the moves
	world.getEntityManager().forEachComponentSet<TransformComponent, const NetworkIdComponent>(
		[&authoritativeMovementData](TransformComponent* transform, const NetworkIdComponent* networkId) {
			const auto it = std::ranges::find_if(authoritativeMovementData, [networkId](const EntityMoveData& moveData) {
				return moveData.networkEntityId == networkId->getId();
			});

			if (it != authoritativeMovementData.end())
			{
				transform->setLocation(it->location);
				transform->setDirection(it->direction);
			}
		}
	);
}
