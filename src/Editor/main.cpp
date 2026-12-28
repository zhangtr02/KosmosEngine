#include "Editor.h"
#include "Runtime/Application.h"

int main()
{
    return Application::run<Editor>({.window = {"Kosmos Editor"}, .renderer = {.vsync = false}});
}
