# The pinned SDL2 release, static. Sets SDL2_INCLUDE_DIRS and SDL2_LIBRARIES as
# find_package(SDL2) does.
FetchContent_Declare(
    SDL2
    URL      https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
    URL_HASH SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
set(SDL2_DISABLE_UNINSTALL ON CACHE BOOL "" FORCE)
if(CMAKE_MSVC_RUNTIME_LIBRARY STREQUAL "MultiThreaded")
    set(SDL_FORCE_STATIC_VCRT ON CACHE BOOL "" FORCE)
endif()
set(BUILD_SHARED_LIBS OFF)
FetchContent_MakeAvailable(SDL2)

# The build tree holds the headers both ways the sources name them: <SDL.h> and
# <SDL2/SDL.h>.
set(SDL2_INCLUDE_DIRS "${sdl2_BINARY_DIR}/include" "${sdl2_BINARY_DIR}/include/SDL2")
string(TOLOWER "${CMAKE_BUILD_TYPE}" _sdl_config)
list(PREPEND SDL2_INCLUDE_DIRS "${sdl2_BINARY_DIR}/include-config-${_sdl_config}"
                               "${sdl2_BINARY_DIR}/include-config-${_sdl_config}/SDL2")
set(SDL2_LIBRARIES SDL2::SDL2main SDL2::SDL2-static)
