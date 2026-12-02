#include "EngineCommon/precomp.h"

#include "GameUtils/Network/GameStateRewinder.h"

#include <bitset>
#include <unordered_map>
#include <unordered_set>

#include <neargye/magic_enum.hpp>

#include "GameData/EcsDefinitions.h"
#include "GameData/LogCategories.h"
#include "GameData/Network/EntityMoveData.h"
#include "GameData/WorldLayer.h"

#include "GameUtils/Network/BoundCheckedHistory.h"

class GameStateRewinder::Impl
{
public:
	using GameState = WorldLayer;

	struct OneUpdateData
	{
		std::unordered_set<ConnectionId> serverInputConfirmedPlayers{};
		bool hasClientInput = false;
		// movement produced on previous update (extracted from game state, used as checksum, not used for simulation)
		std::vector<EntityMoveData> clientMovement;
		// commands generated previous update used to produce state for this update
		Network::GameplayCommandHistoryRecord gameplayCommands;
		// inputs that were used to produce the game state
		GameplayInput::FrameState clientInput;
		std::unordered_map<ConnectionId, GameplayInput::FrameState> serverInput;

		OneUpdateData() = default;
		~OneUpdateData() = default;
		OneUpdateData(const OneUpdateData&) = delete;
		OneUpdateData& operator=(const OneUpdateData&) = delete;
		OneUpdateData(OneUpdateData&&) = default;
		OneUpdateData& operator=(OneUpdateData&&) = default;

		void clear();
	};

	using History = BoundCheckedHistory<OneUpdateData, u32>;

public:
	explicit Impl(const ComponentFactory& componentFactory, const HistoryType historyType)
		: firstAuthoritativeGameState(componentFactory)
	{
		if (historyType == HistoryType::Client)
		{
			lastPredictedGameState = std::make_unique<GameState>(componentFactory);
			lastPredictedUpdateIdx = 0;
		}
	}

	OneUpdateData& getOrCreateRecordByUpdateIdx(const u32 updateIdx)
	{
		Assert(updateIdx < updateHistory.getLastStoredUpdateIdx() + Impl::DEBUG_MAX_FUTURE_UPDATES, "We are trying to append command to an update that is very far in the future. This is probably a bug. updateIndex is %u and last stored update is %u", updateIdx, updateHistory.getLastStoredUpdateIdx());
		return updateHistory.getOrCreateRecordByUpdateIdx(updateIdx);
	}

public:
	// after reaching this number of input frames, the old input will be cleared
	constexpr static u32 MAX_INPUTS_TO_PREDICT = 10;
	constexpr static u32 DEBUG_MAX_FUTURE_UPDATES = 10;

	// history of updates, may contain updates in the future
	History updateHistory;

	// server: this is the last update simulated
	// client: this is the last update that has server-authoritive data
	u32 lastAuthoritativeUpdateIdx = 0;
	GameState firstAuthoritativeGameState;
	// client-only: last update we predicted ahead of server-authoritative simulation
	std::optional<u32> lastPredictedUpdateIdx;
	std::unique_ptr<GameState> lastPredictedGameState;
};

GameStateRewinder::GameStateRewinder(const HistoryType historyType, ComponentFactory& componentFactory)
	: mPimpl(std::make_unique<Impl>(componentFactory, historyType))
	, mHistoryType(historyType)
	, mNotRewindableComponents(componentFactory)
{
}

GameStateRewinder::~GameStateRewinder() = default;

u32 GameStateRewinder::getFirstStoredUpdateIdx() const
{
	return mPimpl->updateHistory.getFirstStoredUpdateIdx();
}

void GameStateRewinder::trimOldUpdates(const u32 firstUpdateToKeep)
{
	SCOPED_PROFILER("GameStateRewinder::trimOldUpdates");
	LogInfo(LOG_STATE_REWINDING, "trimOldUpdates on %s, firstUpdateToKeep=%u", mHistoryType == HistoryType::Client ? "client" : "server", firstUpdateToKeep);

	mPimpl->updateHistory.trimOldUpdates(firstUpdateToKeep, [](Impl::OneUpdateData& removedUpdateData) {
		removedUpdateData.clear();
	});
}

WorldLayer& GameStateRewinder::getFirstAuthoritativeDynamicWorld() const
{
	return mPimpl->firstAuthoritativeGameState;
}

void GameStateRewinder::advanceAuthoritativeUpdateToNextUpdate(const u32 newLastAuthoritativeUpdateIdx)
{
	SCOPED_PROFILER("GameStateRewinder::advanceSimulationToNextUpdate");
	assertNotChangingFarFuture(newLastAuthoritativeUpdateIdx);

	mPimpl->lastAuthoritativeUpdateIdx = newLastAuthoritativeUpdateIdx;

	mPimpl->updateHistory.getOrCreateRecordByUpdateIdx(newLastAuthoritativeUpdateIdx);
}

void GameStateRewinder::advancePredictedUpdateToNextUpdate(const u32 newLastPredictedUpdateIdx)
{
	SCOPED_PROFILER("GameStateRewinder::advancePredictionToNextUpdate");
	assertNotChangingFarFuture(newLastPredictedUpdateIdx);

	mPimpl->lastPredictedUpdateIdx = newLastPredictedUpdateIdx;
}

void GameStateRewinder::appendExternalCommandToHistory(const u32 updateIdx, Network::GameplayCommand::Ptr&& newCommand)
{
	assertNotChangingPast(updateIdx);
	assertNotChangingFarFuture(updateIdx);

	Impl::OneUpdateData& updateData = mPimpl->getOrCreateRecordByUpdateIdx(updateIdx);

	updateData.gameplayCommands.externalCommands.list.push_back(std::move(newCommand));
}

void GameStateRewinder::writeSimulatedCommands(const u32 updateIdx, const Network::GameplayCommandList& updateCommands)
{
	assertNotChangingPast(updateIdx);
	assertNotChangingFarFuture(updateIdx);

	Impl::OneUpdateData& updateData = mPimpl->getOrCreateRecordByUpdateIdx(updateIdx);

	updateData.gameplayCommands.gameplayGeneratedCommands = updateCommands;
}

bool GameStateRewinder::doesUpdateHasAuthoritativeData(const u32 updateIdx) const
{
	assertClientOnly();

	return updateIdx <= mPimpl->lastAuthoritativeUpdateIdx;
}

const Network::GameplayCommandHistoryRecord& GameStateRewinder::getCommandsForUpdate(const u32 updateIdx) const
{
	const Impl::OneUpdateData& updateData = mPimpl->updateHistory.getRecordUnsafe(updateIdx);
	return updateData.gameplayCommands;
}

const GameplayInput::FrameState& GameStateRewinder::getPlayerInput(const ConnectionId connectionId, const u32 updateIdx) const
{
	assertServerOnly();

	static constexpr GameplayInput::FrameState emptyInput;
	const Impl::OneUpdateData& updateData = mPimpl->updateHistory.getRecordUnsafe(updateIdx);

	if (!updateData.serverInputConfirmedPlayers.contains(connectionId))
	{
		ReportError("We shouldn't call getPlayerInput to get input that wasn't confirmed, use getOrPredictPlayerInput instead");
		return emptyInput;
	}

	const auto it = updateData.serverInput.find(connectionId);
	Assert(it != updateData.serverInput.end(), "Trying to get input for player %u for update %u but there is no input for this player", connectionId, updateIdx);
	if (it == updateData.serverInput.end())
	{
		return emptyInput;
	}

	return it->second;
}

const GameplayInput::FrameState& GameStateRewinder::getOrPredictPlayerInput(const ConnectionId connectionId, const u32 updateIdx)
{
	assertServerOnly();
	assertNotChangingFarFuture(updateIdx);

	Impl::OneUpdateData& updateData = mPimpl->getOrCreateRecordByUpdateIdx(updateIdx);
	GameplayInput::FrameState& updateInput = updateData.serverInput[connectionId];
	if (updateData.serverInputConfirmedPlayers.contains(connectionId))
	{
		// we have confirmed or already predicted input for this player, so we don't need to predict anything
		return updateInput;
	}

	// we don't have any input data for this update, so we need to predict it
	const std::optional<u32> lastKnownInputUpdateIdxOption = getLastKnownInputUpdateIdxForPlayer(connectionId);
	if (!lastKnownInputUpdateIdxOption.has_value())
	{
		// we don't have any input data for this player at all, so we can't predict anything
		static constexpr GameplayInput::FrameState emptyInput;
		return emptyInput;
	}
	const u32 lastKnownInputUpdateIdx = lastKnownInputUpdateIdxOption.value();

	const u32 numUpdatesToPredict = updateIdx - lastKnownInputUpdateIdx;

	const GameplayInput::FrameState* predictedInput;
	if (numUpdatesToPredict < Impl::MAX_INPUTS_TO_PREDICT)
	{
		predictedInput = &getPlayerInput(connectionId, lastKnownInputUpdateIdx);
	}
	else
	{
		// we can't predict that far, so assume player is not moving
		static constexpr GameplayInput::FrameState emptyInput;
		predictedInput = &emptyInput;
	}

	updateInput = *predictedInput;

	return updateInput;
}

void GameStateRewinder::addPlayerInput(const ConnectionId connectionId, const u32 updateIdx, const GameplayInput::FrameState& newInput)
{
	assertServerOnly();
	assertNotChangingPast(updateIdx);
	assertNotChangingFarFuture(updateIdx);

	Impl::OneUpdateData& updateData = mPimpl->getOrCreateRecordByUpdateIdx(updateIdx);
	updateData.serverInput[connectionId] = newInput;
	updateData.serverInputConfirmedPlayers.insert(connectionId);
}

std::optional<u32> GameStateRewinder::getLastKnownInputUpdateIdxForPlayer(const ConnectionId connectionId) const
{
	assertServerOnly();

	const Impl::History::ConstReverseRange records = mPimpl->updateHistory.getAllRecordsReverseConst();
	auto lastKnownInputUpdateIt = std::find_if(records.begin(), records.end(), [connectionId](const auto recordPair) {
		return recordPair.record.serverInputConfirmedPlayers.contains(connectionId);
	});

	if (lastKnownInputUpdateIt != records.end())
	{
		return (*lastKnownInputUpdateIt).updateIdx;
	}

	return std::nullopt;
}

std::optional<u32> GameStateRewinder::getLastKnownInputUpdateIdxForPlayers(const std::vector<std::pair<ConnectionId, s32>>& connections) const
{
	assertServerOnly();

	const Impl::History::ConstReverseRange records = mPimpl->updateHistory.getAllRecordsReverseConst();

	auto lastKnownInputUpdateIt = std::find_if(records.begin(), records.end(), [connections](const auto recordPair) {
		return std::all_of(connections.begin(), connections.end(), [recordPair](const auto& pair) {
			return recordPair.record.serverInputConfirmedPlayers.contains(pair.first);
		});
	});

	if (lastKnownInputUpdateIt != records.end())
	{
		return (*lastKnownInputUpdateIt).updateIdx;
	}

	return std::nullopt;
}

u32 GameStateRewinder::getFirstAuthoritativeClientUpdateIdx() const
{
	assertClientOnly();

	return getFirstStoredUpdateIdx();
}

u32 GameStateRewinder::getLastAuthoritativeClientUpdateIdx() const
{
	assertClientOnly();

	return mPimpl->lastAuthoritativeUpdateIdx;
}

std::optional<u32> GameStateRewinder::getLastPredictedClientUpdateIdx() const
{
	assertClientOnly();

	return mPimpl->lastPredictedUpdateIdx;
}

WorldLayer& GameStateRewinder::getLastPredictedDynamicWorld() const
{
	if (mPimpl->lastPredictedGameState)
	{
		return *mPimpl->lastPredictedGameState;
	}

	ReportFatalError("No predicted dynamic world found");
	return mPimpl->firstAuthoritativeGameState;
}

void GameStateRewinder::applyAuthoritativeUpdateState(const u32 updateIdx, std::vector<EntityMoveData>&& authoritativeMovementData, std::vector<Network::GameplayCommand::Ptr>&& commands)
{
	assertClientOnly();
	assertNotChangingFarFuture(updateIdx);

	const u32 firstRecordUpdateIdx = getFirstStoredUpdateIdx();

	if (updateIdx < firstRecordUpdateIdx)
	{
		// we got an update for some old state that we don't have records for, skip it
		return;
	}

	Impl::OneUpdateData& updateData = mPimpl->updateHistory.getOrCreateRecordByUpdateIdx(updateIdx);

	updateData.clientMovement = std::move(authoritativeMovementData);
	updateData.gameplayCommands.gameplayGeneratedCommands.list = std::move(commands);

	AssertFatal(mPimpl->lastAuthoritativeUpdateIdx + 1 == updateIdx, "We jumped over some updates: %d to %d", mPimpl->lastAuthoritativeUpdateIdx, updateIdx);

	mPimpl->lastAuthoritativeUpdateIdx = updateIdx;
}

const std::vector<EntityMoveData>& GameStateRewinder::getMovesForUpdate(const u32 updateIdx)
{
	assertClientOnly();

	return mPimpl->updateHistory.getRecordUnsafe(updateIdx).clientMovement;
}

void GameStateRewinder::resetPredictedGameState()
{
	AssertFatal(mPimpl->lastPredictedGameState, "Last predicted game state was nullptr");

	mPimpl->lastPredictedGameState->overrideBy(mPimpl->firstAuthoritativeGameState);
}

std::vector<GameplayInput::FrameState> GameStateRewinder::getLastInputs(const size_t size, const u32 lastUpdateIdx) const
{
	assertClientOnly();

	std::vector<GameplayInput::FrameState> result;

	AssertFatal(lastUpdateIdx > getFirstStoredUpdateIdx(), "We are trying to get input for update (%u) that is before the first stored update (%u)", lastUpdateIdx, getFirstStoredUpdateIdx());

	const size_t inputSize = std::min(size, static_cast<size_t>(lastUpdateIdx - getFirstStoredUpdateIdx() + 1));
	result.reserve(inputSize);

	const u32 firstInputUpdate = std::max(getFirstStoredUpdateIdx(), static_cast<u32>(lastUpdateIdx + 1 - inputSize));

	const Impl::History::ConstForwardRange records = mPimpl->updateHistory.getRecordsUnsafeConst(firstInputUpdate, lastUpdateIdx);
	for (const auto [updateData, updateIdx] : records)
	{
		// first update may not have input set yet
		if (updateIdx != firstInputUpdate || hasInputForUpdate(updateIdx))
		{
			result.push_back(getInputForUpdate(updateIdx));
		}
	}

	return result;
}

bool GameStateRewinder::hasInputForUpdate(const u32 updateIdx) const
{
	assertClientOnly();

	const Impl::OneUpdateData& updateData = mPimpl->updateHistory.getRecordUnsafe(updateIdx);
	return updateData.hasClientInput;
}

const GameplayInput::FrameState& GameStateRewinder::getInputForUpdate(const u32 updateIdx) const
{
	assertClientOnly();

	const Impl::OneUpdateData& updateData = mPimpl->updateHistory.getRecordUnsafe(updateIdx);
	Assert(updateData.hasClientInput, "We are trying to get input for update (%u) that doesn't have the input set", updateIdx);
	return updateData.clientInput;
}

void GameStateRewinder::setInputForUpdate(const u32 updateIdx, const GameplayInput::FrameState& newInput)
{
	assertClientOnly();
	assertNotChangingPast(updateIdx);

	Impl::OneUpdateData& updateData = mPimpl->getOrCreateRecordByUpdateIdx(updateIdx);
	if (!updateData.hasClientInput)
	{
		updateData.clientInput = newInput;
		updateData.hasClientInput = true;
	}
#ifdef DEBUG_CHECKS
	else
	{
		if (updateData.clientInput != newInput)
		{
			ReportError("We got different input by resimulating an update, this is probably a bug");
		}
	}
#endif // DEBUG_CHECKS
}

void GameStateRewinder::setInitialClientUpdateIndexes(const u32 newLastAuthoritativeIdx, const u32 newLastPredictedUpdateIdx)
{
	assertClientOnly();

	LogInfo(LOG_STATE_REWINDING, "Client sets predicted update index to %u, and last authoritative update index to %u", newLastPredictedUpdateIdx, newLastAuthoritativeIdx);

	// we apply this before we start simulating the game on the client, so we shouldn't have populated anything in the history
	Assert(mPimpl->updateHistory.getFirstStoredUpdateIdx() == 0, "Expected first stored update index to be zero");
	Assert(mPimpl->updateHistory.getLastStoredUpdateIdx() == 0, "Expected last stored update index to be zero");
	Assert(mCurrentTimeData.lastFixedUpdateIndex == 0, "Expected last fixed update index be zero");

	mCurrentTimeData.lastFixedUpdateTimestamp.increaseByUpdateCount(static_cast<s32>(newLastPredictedUpdateIdx));
	mCurrentTimeData.lastFixedUpdateIndex = newLastPredictedUpdateIdx;
	const u32 newLastStoredUpdateIdx = mPimpl->updateHistory.getLastStoredUpdateIdx() + newLastPredictedUpdateIdx;
	mPimpl->updateHistory.setLastStoredUpdateIdxAndCleanNegativeUpdates(newLastStoredUpdateIdx);
	mIsInitialClientUpdateIndexSet = true;
	mPimpl->lastAuthoritativeUpdateIdx = newLastAuthoritativeIdx;
	mPimpl->lastPredictedUpdateIdx = newLastPredictedUpdateIdx;
}

void GameStateRewinder::setWorldInitializeFn(std::function<WorldInitializeFnSignature>&& worldInitializeFn)
{
	mWorldInitializeFn = std::move(worldInitializeFn);
}

void GameStateRewinder::resetAuthoritativeWorld()
{
	mPimpl->firstAuthoritativeGameState.clear();
	if (mWorldInitializeFn)
	{
		mWorldInitializeFn(*this, mPimpl->firstAuthoritativeGameState);
	}
}

void GameStateRewinder::assertServerOnly() const
{
	AssertFatal(mHistoryType == HistoryType::Server, "This method should only be called on the server");
}

void GameStateRewinder::assertClientOnly() const
{
	AssertFatal(mHistoryType == HistoryType::Client, "This method should only be called on the client");
}

void GameStateRewinder::assertNotChangingPast(const u32 changedUpdateIdx) const
{
	Assert(changedUpdateIdx > mCurrentTimeData.lastFixedUpdateIndex, "We are trying to make a change to an update that is in the past. changedUpdateIdx is %u and last fixed update is %u", changedUpdateIdx, mCurrentTimeData.lastFixedUpdateIndex);
}

void GameStateRewinder::assertNotChangingFarFuture(const u32 changedUpdateIdx) const
{
	Assert(changedUpdateIdx < mCurrentTimeData.lastFixedUpdateIndex + Impl::DEBUG_MAX_FUTURE_UPDATES, "We are trying to make a change to an update that is very far in the future. This is probably a bug. changedUpdateIdx is %u and last fixed update is %u", changedUpdateIdx, mCurrentTimeData.lastFixedUpdateIndex);
}

void GameStateRewinder::Impl::OneUpdateData::clear()
{
	serverInputConfirmedPlayers.clear();
	hasClientInput = false;
	clientMovement.clear();
	gameplayCommands.gameplayGeneratedCommands.list.clear();
	gameplayCommands.externalCommands.list.clear();
	clientInput = {};
	serverInput.clear();
}
