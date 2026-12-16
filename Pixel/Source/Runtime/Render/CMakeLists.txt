add_subdirectory(Assets)
# CPU presentation consumes gameplay camera policy and committed world state.
add_library(PixelPresentation STATIC
    CalendarLighting.cpp
    Lighting/LightSolver.cpp Lighting/LightingCache.cpp
    WorldGridFrame.cpp WindVisualFrame.cpp FormulaFrame.cpp DeviceFrame.cpp ActorFrame.cpp ItemFrame.cpp MonsterFrame.cpp ForceGardenFrame.cpp BiomeFrame.cpp PixelWorldPresentation.cpp GamePresentation.cpp BackgroundView.cpp CharacterAnimation.cpp)
target_link_libraries(PixelPresentation PUBLIC PixelGameplay PixelCamera PixelAssets Axiom::Core)

# Runtime supplies the real RHI backend; CPU tests supply mocks and shader lookup.
add_library(PixelRender STATIC
    PixelRender.cpp Wind/LbmDevice.cpp Passes/RenderResources.cpp Passes/UploadPass.cpp
    Passes/WorldPass.cpp Passes/WindPass.cpp Passes/SceneObjectsPass.cpp
    Passes/CharacterPass.cpp Passes/PostProcessPass.cpp UI/CanvasOverlay.cpp)
target_link_libraries(PixelRender PUBLIC PixelPresentation PixelUI)
