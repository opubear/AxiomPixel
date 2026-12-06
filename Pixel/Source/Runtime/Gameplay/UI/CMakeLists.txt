add_library(PixelUI STATIC InventoryUI.cpp InventoryPainter.cpp NativeText.cpp CanvasPainter.cpp GameMenuUI.cpp)
target_link_libraries(PixelUI PUBLIC PixelObservationValues PixelWorld PRIVATE Axiom::Text Axiom::Localization)
