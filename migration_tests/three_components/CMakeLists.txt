#
# Three components (Producer -> Processor -> Consumer) that are deployed in
# three separate processes and talk to each other over the CORBA transport,
# plus a checker program that drives and verifies them.
#
cmake_minimum_required(VERSION 3.5)
project(mig_test)

find_package(OROCOS-RTT REQUIRED COMPONENTS rtt-scripting rtt-transport-corba)
include(${OROCOS-RTT_USE_FILE_PATH}/UseOROCOS-RTT.cmake)

orocos_component(mig_test src/components.cpp)

orocos_executable(mig_test_checker src/checker.cpp)
target_link_libraries(mig_test_checker ${OROCOS-RTT_CORBA_LIBRARIES})

orocos_generate_package()
