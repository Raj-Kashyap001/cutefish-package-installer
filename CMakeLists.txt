cmake_minimum_required(VERSION 3.16)
project(cutefish-package-installer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(CutefishToolkit 1.0 REQUIRED)

add_executable(cutefish-package-installer main.cpp)
target_link_libraries(cutefish-package-installer PRIVATE Cutefish::Toolkit)

install(TARGETS cutefish-package-installer RUNTIME DESTINATION bin)
install(FILES cutefish-package-installer.desktop DESTINATION share/applications)