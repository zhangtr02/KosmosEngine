#pragma once

#include "Engine.h"
#include "Platform/Window.h"
#include <cstdlib>
#include <exception>
#include <iostream>
#include <utility>

// Both front ends own their frame policy, including how to handle a close request.
class Application
{
  public:
    template <class Client, class... Args> static int run(const char* title, Args&&... args)
    {
        try
        {
            Application app;
            Window window({title});
            if (!app.waitForWindow(window))
                return EXIT_SUCCESS;
            Engine engine(window);
            Client client(window, engine, std::forward<Args>(args)...);
            for (;;)
            {
                window.pollEvents();
                // Let the client handle close requests, including an unsaved scene.
                app.waitForWindow(window);
                if (!client.frame(app.nextFrame()))
                    break;
            }
            return EXIT_SUCCESS;
        }
        catch (const std::exception& error)
        {
            std::cerr << error.what() << '\n';
            return EXIT_FAILURE;
        }
    }

  private:
    bool waitForWindow(Window& window);
    float nextFrame();

    double previousTime_ = 0;
};
