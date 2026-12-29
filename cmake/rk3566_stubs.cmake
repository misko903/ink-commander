# An empty libinkview.so to link against, see rk3566.cmake. A function missing here fails the linking.
set(STUBS ${CMAKE_BINARY_DIR}/stubs)
set(INKVIEW_CALLS ClearScreen CloseApp CloseProgressbar Dialog Dialog3 DrawBitmap DrawPanel DrawTextRect FillArea FullUpdate
    DrawRect GetBookCover GetBookInfo LoadJPEG LoadPNGStretch StretchBitmap GetDeviceModel GetOrientation GetSoftwareVersion InkViewMain OpenBook OpenFont OpenKeyboard
    OpenProgressbar PanelHeight PartialUpdate ScreenHeight ScreenWidth SetFont SetHardTimer SetOrientation
    SetPanelType StringWidth UpdateProgressbar currentLang iv_get_default_font)
set(code "")
foreach(call ${INKVIEW_CALLS})
    string(APPEND code "void ${call}(void) {}\n")
endforeach()
file(WRITE ${STUBS}/inkview.c "${code}")
add_library(inkview SHARED ${STUBS}/inkview.c)
set_target_properties(inkview PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${STUBS})
target_compile_options(inkview PRIVATE -fno-builtin)
set(PB_SYSROOT ${STUBS})
foreach(header inkview.h hwconfig.h)  # the rest of the sysroot belongs to another libc
    configure_file(${PB_SDK}/usr/arm-obreey-linux-gnueabi/sysroot/usr/local/include/${header}
        ${STUBS}/usr/local/include/${header} COPYONLY)
endforeach()
foreach(header zlib.h zconf.h)  # inkview.h includes them, and the cross compiler has none of its own
    configure_file(${PB_SDK}/usr/arm-obreey-linux-gnueabi/sysroot/usr/include/${header}
        ${STUBS}/usr/local/include/${header} COPYONLY)
endforeach()
