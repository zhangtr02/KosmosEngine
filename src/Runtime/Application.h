#pragma once

#include "Engine.h"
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
            auto* window = app.createWindow(title);
            Engine engine(window);
            Client client(window, engine, std::forward<Args>(args)...);
            while (client.frame(app.nextFrame()))
            {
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
    Application();
    ~Application();
    GLFWwindow* createWindow(const char* title);
    float nextFrame();

    double previousTime_ = 0;
};
