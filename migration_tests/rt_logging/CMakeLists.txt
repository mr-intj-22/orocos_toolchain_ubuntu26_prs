#
# A component that logs through OCL's real-time logging (OCL::logging), used
# to check the logging service and its appenders.
#
cmake_minimum_required(VERSION 3.5)
project(mig_test_logging)

find_package(OROCOS-RTT REQUIRED)
include(${OROCOS-RTT_USE_FILE_PATH}/UseOROCOS-RTT.cmake)

orocos_use_package(ocl-logging REQUIRED)

orocos_component(mig_test_logging src/log_emitter.cpp)
orocos_generate_package()
