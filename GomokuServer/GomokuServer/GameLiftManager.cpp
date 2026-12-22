/*
* Copyright 2017 Amazon.com, Inc. or its affiliates. All Rights Reserved.
*
* Licensed under the Apache License, Version 2.0 (the "License").
* You may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
*  http://aws.amazon.com/apache2.0
*
* or in the "license" file accompanying this file. This file is distributed
* on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either
* express or implied. See the License for the specific language governing
* permissions and limitations under the License.
*/
#include "stdafx.h"
#include <aws/gamelift/server/GameLiftServerAPI.h>
#include <aws/gamelift/server/model/GetFleetRoleCredentialsRequest.h>
#include <aws/gamelift/server/model/GetFleetRoleCredentialsResult.h>
#include <aws/gamelift/server/CustomLoggerConfiguration.h>
#include <aws/core/Aws.h>
#include <aws/core/auth/AWSCredentialsProvider.h>
#include <aws/core/client/ClientConfiguration.h>
#include <aws/sqs/SQSClient.h>
#include <aws/sqs/model/SendMessageBatchRequest.h>
#include <aws/sqs/model/SendMessageBatchResult.h>
#include "Log.h"
#include "SharedStruct.h"
#include "GameLiftManager.h"
#include "GameSession.h"
#include "json11.hpp"
using namespace json11;
std::unique_ptr<GameLiftManager> GGameLiftManager(nullptr);
Aws::Auth::AWSCredentials GetAWSCredentials(const std::string& roleArn);

static void SdkLogCallback(Aws::GameLift::Server::LogLevel level, const char* message, void*)
{
	FILE* file = nullptr;
	if (0 == fopen_s(&file, "C:\\game\\sdk.log", "a") && file)
	{
		fprintf(file, "[%d] %s\n", static_cast<int>(level), message);
		fclose(file);
	}
}

GameLiftManager::GameLiftManager() : mActivated(false), mCheckTerminationCount(0), mPlayerReadyCount(0)
{
}

bool GameLiftManager::InitializeGameLift(int listenPort)
{
	try
	{
		// Route SDK logs to a file that GameLift collects with the session logs.
		Aws::GameLift::Server::CustomLoggerConfiguration logConfig(
			SdkLogCallback, nullptr, Aws::GameLift::Server::LogLevel::Trace);
		Aws::GameLift::Server::InitCustomLogger(logConfig);

		// Managed EC2 fleet: InitSDK() discovers the compute environment and connects to GameLift.
		auto initOutcome = Aws::GameLift::Server::InitSDK();
		if (!initOutcome.IsSuccess())
		{
			GConsoleLog->PrintOut(true, "[GAMELIFT] InitSDK Fail: %s\n",
				initOutcome.GetError().GetErrorMessage().c_str());
			return false;
		}
		auto versionOutcome = Aws::GameLift::Server::GetSdkVersion();
		if (versionOutcome.IsSuccess())
		{
			GConsoleLog->PrintOut(true, "[GAMELIFT] Server SDK Version: %s\n",
				versionOutcome.GetResult().c_str());
		}
		std::string serverOut("C:\\game\\serverOut.log");
		std::string sdkLog("C:\\game\\sdk.log");
		std::string sdkLogsDir("C:\\game\\logs");
		std::string crashLog("C:\\game\\crash.log");
		std::string crashDump("C:\\game\\crash.dmp");
		std::vector<std::string> logPaths;
		logPaths.push_back(serverOut);
		logPaths.push_back(sdkLog);
		logPaths.push_back(sdkLogsDir);
		logPaths.push_back(crashLog);
		logPaths.push_back(crashDump);
		auto processReadyParameter = Aws::GameLift::Server::ProcessParameters(
			std::bind(&GameLiftManager::OnStartGameSession, this, std::placeholders::_1),
			std::bind(&GameLiftManager::OnProcessTerminate, this),
			std::bind(&GameLiftManager::OnHealthCheck, this),
			listenPort, Aws::GameLift::Server::LogParameters(logPaths)
		);
		auto readyOutcome = Aws::GameLift::Server::ProcessReady(processReadyParameter);
		if (!readyOutcome.IsSuccess())
		{
			GConsoleLog->PrintOut(true, "[GAMELIFT] ProcessReady Fail: %s\n",
				readyOutcome.GetError().GetErrorMessage().c_str());
			return false;
		}
		mActivated = true;
		GConsoleLog->PrintOut(true, "[GAMELIFT] ProcessReady Success (Listen port:%d)\n", listenPort);
		return true;
	}
	catch (int exception)
	{
		GConsoleLog->PrintOut(true, "Exception Code: %d\n", exception);
		return false;
	}
}

void GameLiftManager::SetSQSClientInfo(const std::string& region, const std::string& url, const std::string& role)
{
	mSQSUrl = url;
	mSQSRegion = region;
	mSQSRole = role;
}

void GameLiftManager::SendGameResultToSQS(const std::string& blackJson, const std::string& whiteJson) const
{
	try
	{
		/// Setup SQS Client
		Aws::Client::ClientConfiguration config;
		config.scheme = Aws::Http::Scheme::HTTPS;
		config.connectTimeoutMs = 10000;
		config.requestTimeoutMs = 10000;
		config.region = mSQSRegion;
		Aws::Auth::AWSCredentials cred = GetAWSCredentials(mSQSRole);
		if (cred.GetAWSAccessKeyId().empty())
		{
			GConsoleLog->PrintOut(true, "SQS SendMessageBatch skipped: fleet role credentials unavailable\n");
			return;
		}
		Aws::SQS::SQSClient sqsClient(cred, config);
		Aws::SQS::Model::SendMessageBatchRequest smReq;
		smReq.SetQueueUrl(mSQSUrl);
		std::vector<Aws::SQS::Model::SendMessageBatchRequestEntry> items;
		Aws::SQS::Model::SendMessageBatchRequestEntry item1, item2;
		item1.SetId("msg_player_001");
		item1.SetMessageBody(blackJson);
		item2.SetId("msg_player_002");
		item2.SetMessageBody(whiteJson);
		items.push_back(item1);
		items.push_back(item2);
		smReq.SetEntries(items);
		auto result = sqsClient.SendMessageBatch(smReq);
		if (!result.IsSuccess())
		{
			GConsoleLog->PrintOut(true, "SQS SendMessageBatch Error: %s\n", result.GetError().GetMessageA().c_str());
		}
	}
	catch (int exception)
	{
		GConsoleLog->PrintOut(true, "Exception Code: %d\n", exception);
	}
}

void GameLiftManager::FinalizeGameLift()
{
	Aws::GameLift::Server::Destroy();
}

bool GameLiftManager::AcceptPlayerSession(std::shared_ptr<PlayerSession> psess, const std::string& playerSessionId)
{
	FastSpinlockGuard lock(mLock);
	auto outcome = Aws::GameLift::Server::AcceptPlayerSession(playerSessionId);
	if (outcome.IsSuccess())
	{
		mGameSession->PlayerEnter(psess);
		return true;
	}
	GConsoleLog->PrintOut(true, "[GAMELIFT] AcceptPlayerSession Fail: %s\n", outcome.GetError().GetErrorMessage().c_str());
	return false;
}

void GameLiftManager::RemovePlayerSession(std::shared_ptr<PlayerSession> psess, const std::string& playerSessionId)
{
	FastSpinlockGuard lock(mLock);
	auto outcome = Aws::GameLift::Server::RemovePlayerSession(playerSessionId);
	if (outcome.IsSuccess())
	{
		mGameSession->PlayerLeave(psess);
	}
	else
	{
		GConsoleLog->PrintOut(true, "[GAMELIFT] RemovePlayerSession Fail: %d %s\n",
			outcome.GetError().GetErrorType(),
			outcome.GetError().GetErrorName().c_str());
	}
	if (++mCheckTerminationCount < MAX_PLAYER_PER_GAME)
		return;
	if (mGameSession->IsEnd() && mActivated)
	{
		GConsoleLog->PrintOut(true, "[GAMELIFT] Terminate GameSession\n");
		TerminateGameSession(37);
	}
}

void GameLiftManager::OnStartGameSession(Aws::GameLift::Server::Model::GameSession myGameSession)
{
	GConsoleLog->PrintOut(true, "[GAMELIFT] OnStartGameSession callback entered\n");
	FastSpinlockGuard lock(mLock);
	Aws::GameLift::Server::ActivateGameSession();
	/// create a game session
	mGameSession = std::make_shared<GameSession>();
	mMatchMakerData = myGameSession.GetMatchmakerData();
	GConsoleLog->PrintOut(true, "[GAMELIFT] OnStartGameSession Success (GameSessionId:%s)\n",
		myGameSession.GetGameSessionId().c_str());
}

void GameLiftManager::OnProcessTerminate()
{
	GConsoleLog->PrintOut(true, "[GAMELIFT] OnProcessTerminate callback entered\n");
	FastSpinlockGuard lock(mLock);
	// game-specific tasks required to gracefully shut down a game session,
	// such as notifying players, preserving game state data, and other cleanup
	if (mActivated)
	{
		GConsoleLog->PrintOut(true, "[GAMELIFT] OnProcessTerminate Success\n");
		TerminateGameSession(0xDEAD);
	}
}

void GameLiftManager::TerminateGameSession(int exitCode)
{
	mGameSession.reset(); ///< explicitly release
	GConsoleLog->PrintOut(true, "[GAMELIFT] ProcessEnding, exitCode=%d\n", exitCode);
	Aws::GameLift::Server::ProcessEnding();
	mActivated = false;
	::TerminateProcess(::GetCurrentProcess(), exitCode);
}

void GameLiftManager::CheckReadyAll()
{
	if (MAX_PLAYER_PER_GAME != InterlockedIncrement(&mPlayerReadyCount))
		return;
	mGameSession->BroadcastGameStart();
}

int GameLiftManager::FindScoreFromMatchData(const std::string& playerName) const
{
	std::string err;
	const auto json = Json::parse(mMatchMakerData, err);
	for (auto& team : json["teams"].array_items())
	{
		for (auto& player : team["players"].array_items())
		{
			if (player["playerId"].string_value() == playerName)
			{
				return player["attributes"]["score"]["valueAttribute"].int_value();
			}
		}
	}
	return 0;
}

Aws::Auth::AWSCredentials GetAWSCredentials(const std::string& roleArn)
{
	// Server SDK 5.x returns temporary credentials for the fleet's IAM role.
	Aws::GameLift::Server::Model::GetFleetRoleCredentialsRequest request;
	request.SetRoleArn(roleArn);
	request.SetRoleSessionName("GomokuSession");
	auto outcome = Aws::GameLift::Server::GetFleetRoleCredentials(request);
	if (!outcome.IsSuccess())
	{
		GConsoleLog->PrintOut(true, "GetFleetRoleCredentials Fail: %s\n",
			outcome.GetError().GetErrorMessage().c_str());
		return Aws::Auth::AWSCredentials("", "");
	}
	const auto& credentials = outcome.GetResult();
	return Aws::Auth::AWSCredentials(credentials.GetAccessKeyId(),
		credentials.GetSecretAccessKey(),
		credentials.GetSessionToken());
}
