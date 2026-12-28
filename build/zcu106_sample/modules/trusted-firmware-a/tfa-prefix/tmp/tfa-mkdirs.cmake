# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/home/ubuntu/zephyrproject/modules/tee/tf-a/trusted-firmware-a")
  file(MAKE_DIRECTORY "/home/ubuntu/zephyrproject/modules/tee/tf-a/trusted-firmware-a")
endif()
file(MAKE_DIRECTORY
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/tfa"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix/tmp"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix/src/tfa-stamp"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix/src"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix/src/tfa-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix/src/tfa-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample/modules/trusted-firmware-a/tfa-prefix/src/tfa-stamp${cfgdir}") # cfgdir has leading slash
endif()
