#include <App/App.h>
#include <App/MailWindow.h>
#include <CZ/Marco/MApp.h>
#include <CZ/Marco/MTheme.h>
#include <CZ/Core/CZTimer.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace CZ;
using namespace ML;

int main(int argc, char **argv)
{
    MAppRequest request;

    for (int i = 1; i < argc; i++)
    {
        const std::string arg { argv[i] };

        if (arg == "--show" && i + 1 < argc)
        {
            request.action = "show";
            request.parameters = { argv[++i] };
        }
        else if (arg == "--compose")
            request.action = "compose";
        else if (!arg.starts_with('-'))
            request.files = { arg }; // Or a mailto: link
        else
        {
            printf("Usage: cz-mail [--show MESSAGE | --compose | mailto:ADDRESS | FILE.eml]\n\n"
                   "The mail of the Internet accounts (System Settings), kept up to date by cz-taskd\n"
                   "(the cz-mail-task task) in %s even while Mail isn't running.\n"
                   "Running it again brings the open window forward.\n\n"
                   "  --show MESSAGE   Shows a message (\"outbox\": the ones waiting to be sent)\n"
                   "  --compose        Writes a new message\n"
                   "  mailto:ADDRESS   Writes a message to someone\n"
                   "  FILE.eml         Opens a message saved in a file\n",
                   Files::Dir().c_str());
            return arg != "--help" && arg != "-h";
        }
    }

    // Already running: that one does it
    if (request.send("org.cuarzo.Mail"))
        return 0;

    auto app { MApp::Make() };

    if (!app)
        return 1;

    app->setAppId("org.cuarzo.Mail");
    MTheme::CSDMoveOutset = 60; // The window is also dragged by the space above the title
    App::Load();
    app->setRequestHandler(App::Handle);
    App::InitMenuBar();

    // Only what was asked for (a message to write, a file), or the main window
    if (request.action.empty() && request.files.empty())
    {
        App::Window().setMapped(true);
        App::AskForAccounts();
    }
    else
        App::Handle(request);

    // For scripts and tests: commands run a second apart ("new-message,close")
    std::vector<std::string> commands;

    if (const char *list { getenv("MAIL_COMMANDS") })
        commands = Split(list, ',');

    CZTimer commandTimer;
    size_t next { 0 };
    commandTimer.setCallback([&](CZTimer *timer){
        if (next >= commands.size())
            return;

        App::Window().command(commands[next]);

        if (++next < commands.size())
            timer->start(1000);
    });

    if (!commands.empty())
        commandTimer.start(1500);

    const int code { app->run() };
    App::Unload();
    return code;
}
