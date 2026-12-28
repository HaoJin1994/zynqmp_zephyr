# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample")
  file(MAKE_DIRECTORY "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample")
endif()
file(MAKE_DIRECTORY
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/zcu106_sample"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix/tmp"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix/src/zcu106_sample-stamp"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix/src"
  "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix/src/zcu106_sample-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix/src/zcu106_sample-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/home/ubuntu/work/zynqmp_zcu106_zephyr/zcu106_sample/build/_sysbuild/sysbuild/images/zcu106_sample-prefix/src/zcu106_sample-stamp${cfgdir}") # cfgdir has leading slash
endif()
