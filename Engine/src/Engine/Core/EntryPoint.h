#pragma once

#include "Engine/Core/Application.h"
#include "Engine/Core/Log.h"
#include "Engine/Core/LongPaths.h"
#include "Engine/Diagnostics/CrashHandler.h"
#include "Engine/Jobs/JobSystem.h"

#include <exception>
#include <stdexcept>
#include <string>
#include <typeinfo>

extern Engine::Application* Engine::CreateApplication(ApplicationCommandLineArgs args);

int main(int argc, char** argv)
{
    Engine::Log::Init();
    if (!Engine::EnableLongPaths())
        Engine::Log::Warn("This Windows version cannot use paths longer than 259 characters");
    Engine::CrashHandler::Install();

    int exitCode = 0;
    std::string failure;
    Engine::Application* application = nullptr;

    try
    {
        Engine::JobSystem::Get().Initialize();
        application = Engine::StartApplication({ argc, argv }, &Engine::CreateApplication);
        application->Run();
    }
    catch (const std::exception& exception)
    {
        failure = exception.what();
        // The engine states a start that failed, or a check that failed in an automated run,
        // as a plain runtime_error. Anything else is a defect and gets a crash report.
        const bool stated = typeid(exception) == typeid(std::runtime_error)
            && (!application || application->GetSpecification().Window.Background);
        if (!stated)
        {
            Engine::Log::Error("Unhandled exception: ", failure);
            const auto reportPath = Engine::CrashHandler::WriteReport("Unhandled C++ exception", failure);
            Engine::Log::Error("Crash report: ", reportPath.string());
        }
        exitCode = 1;
    }
    catch (...)
    {
        failure = "Unhandled unknown exception";
        Engine::Log::Error(failure);
        const auto reportPath = Engine::CrashHandler::WriteReport("Unhandled unknown exception");
        Engine::Log::Error("Crash report: ", reportPath.string());
        exitCode = 1;
    }

    const bool started = application != nullptr;
    Engine::DestroyApplicationThenShutdownJobs(application);
    Engine::CrashHandler::Shutdown();
    Engine::Log::Shutdown();
    // After the teardown, so that the reason is the last line anyone sees.
    if (exitCode != 0)
    {
        Engine::ShowFailureToPerson(failure, started);
        Engine::Log::Error("Stopped: ", failure);
    }
    return exitCode;
}
