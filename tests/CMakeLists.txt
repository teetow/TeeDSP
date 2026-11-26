add_executable(TeeDspLevelerTests
    LevelerTests.cpp
)

target_link_libraries(TeeDspLevelerTests PRIVATE teedsp_dsp)

add_test(NAME TeeDspLevelerTests COMMAND TeeDspLevelerTests)

add_executable(TeeDspWaterfallTests
    WaterfallTests.cpp
    ../src/ui/VisualizerWindow.cpp
)
target_link_libraries(TeeDspWaterfallTests PRIVATE Qt6::Widgets)
add_test(NAME TeeDspWaterfallTests COMMAND ${CMAKE_COMMAND} -E env
    "QT_QPA_PLATFORM=offscreen" "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
    $<TARGET_FILE:TeeDspWaterfallTests>)
