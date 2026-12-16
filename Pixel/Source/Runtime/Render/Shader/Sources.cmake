# Register game-owned shaders before configuring the engine shader compiler.
set(AXIOM_APPLICATION_SHADER_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/LbmEdit.Comp.slang"
    "${CMAKE_CURRENT_LIST_DIR}/LbmStep.Comp.slang"
    "${CMAKE_CURRENT_LIST_DIR}/LbmBoundary.Comp.slang"
    "${CMAKE_CURRENT_LIST_DIR}/LbmVelocity.Comp.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DFullscreen.Vert.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DWorldGrid.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DPostProcess.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DLightPostProcess.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/PixelInventoryUI.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DCharacter.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DMonster.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DFormula.Frag.slang"
    "${CMAKE_CURRENT_LIST_DIR}/Pixel2DWind.Frag.slang")
