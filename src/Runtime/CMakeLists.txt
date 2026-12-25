add_library(KosmosRuntime STATIC
    Application.cpp Application.h
    AssetLoader.cpp AssetLoader.h
    Engine.cpp Engine.h
    PlaySession.cpp PlaySession.h
    Camera/CameraControllerSystem.cpp Camera/CameraControllerSystem.h
    Camera/FreeFlightController.cpp Camera/FreeFlightController.h
    Camera/ViewportCamera.cpp Camera/ViewportCamera.h
    Simulation/CharacterController.cpp Simulation/CharacterController.h
    Simulation/CharacterSystem.cpp Simulation/CharacterSystem.h
    Simulation/MotionSystem.cpp Simulation/MotionSystem.h
    Simulation/PhysicsSystem.cpp Simulation/PhysicsSystem.h
    Simulation/TransformInterpolation.cpp Simulation/TransformInterpolation.h
)
target_link_libraries(KosmosRuntime PUBLIC KosmosProject KosmosPlatform KosmosInput
    KosmosScene KosmosPhysics KosmosRenderer)
