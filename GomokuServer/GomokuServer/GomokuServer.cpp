/*
* Copyright 2017 Amazon.com, Inc. or its affiliates. All Rights Reserved.
*
* Licensed under the Apache License, Version 2.0 (the "License").
* You may not use this file except in compliance with the License.
* A copy of the License is located at
*
*  http://aws.amazon.com/apache2.0
*
* or in the "license" file accompanying this file. This file is distributed
* on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either
* express or implied. See the License for the specific language governing
* permissions and limitations under the License.
*/

#include "stdafx.h"
#include "Exception.h"
#include "Log.h"
#include "Session.h"
#include "IocpManager.h"
#include "GameLiftManager.h"
#include "INIReader.h"

#include <aws/core/Aws.h>
#include <thread>

static std::string GetExecutableDirectory()
{
	char path[MAX_PATH] = {};
	DWORD length = GetModuleFileNameA(NULL, path, MAX_PATH);
	std::string fullPath(path, length);
	size_t pos = fullPath.find_last_of("\\/");
	return pos == std::string::npos ? std::string(".") : fullPath.substr(0, pos);
}

int main(int argc, char* argv[])
{
	try
	{
		GConsoleLog.reset(new ConsoleLog("C:\\game\\serverOut.log"));
		Aws::SDKOptions options;
		Aws::InitAPI(options);

		int portNum = 0;

		LThreadType = THREAD_MAIN;

		/// for dump on crash
		SetUnhandledExceptionFilter(ExceptionFilter);

		// GameLift may launch with the build root as CWD, so load config.ini next to the exe.
		const std::string configPath = GetExecutableDirectory() + "\\config.ini";
		char cwd[MAX_PATH] = {};
		GetCurrentDirectoryA(MAX_PATH, cwd);
		GConsoleLog->PrintOut(true, "CWD: %s\nConfig: %s\n", cwd, configPath.c_str());
		INIReader iniReader(configPath);
		if (iniReader.ParseError() < 0)
		{
			GConsoleLog->PrintOut(true, "config.ini not found: %s\n", configPath.c_str());
			return 0;
		}

		/// GameLift fleet opens the configured port range. Use a fixed port from config.ini by default.
		portNum = iniReader.GetInteger("config", "GAME_PORT", 49152);
		/// command-line override for local testing
		if (argc >= 2)
			portNum = atoi(argv[1]);

		/// GameLift
		GGameLiftManager.reset(new GameLiftManager);

		const std::string& sqs_endpoint = iniReader.Get("config", "SQS_ENDPOINT", "SQS_ENDPOINT");
		const std::string& sqs_role = iniReader.Get("config", "ROLE_ARN", "ROLE_ARN");
		const std::string& sqs_region = iniReader.Get("config", "SQS_REGION", "SQS_REGION");

		//?

		GGameLiftManager->SetSQSClientInfo(sqs_region, sqs_endpoint, sqs_role);

		/// Global Managers
		GIocpManager.reset(new IocpManager);

		if (false == GIocpManager->Initialize(portNum))
			return -1;

		/// Gamelift init/start!
		if (false == GGameLiftManager->InitializeGameLift(portNum))
			return -1;

		if (false == GIocpManager->StartIoThreads())
			return -1;

		GConsoleLog->PrintOut(true, "Start Server\n");

		std::thread([]()
		{
			while (true)
			{
				GConsoleLog->PrintOut(true, "[HEARTBEAT] alive\n");
				Sleep(5000);
			}
		}).detach();

		GIocpManager->StartAccept(); ///< block here...

		GConsoleLog->PrintOut(true, "Accept Done\n");

		GIocpManager->Finalize();

		/// Gamelift end!
		GGameLiftManager->FinalizeGameLift();

		GConsoleLog->PrintOut(true, "End Server\n");

		Aws::ShutdownAPI(options);

		GConsoleLog->PrintOut(true, "Main: returning 0\n");

		return 0;
	}
	catch (int exception)
	{
		GConsoleLog->PrintOut(true, "Exception Code: %d\n", exception);
	}
	return 0;
}

