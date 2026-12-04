# Release naming shared by the CI packaging scripts (Documentation/packaging.md).
# Sets `version` (x.y.z from project(VERSION), the single version source) and
# `release`: the same, plus the suffix of a release tag `vx.y.z-<suffix>`
# (for example v0.7.0-bots.1), used in archive names and BUILD.txt.
# A tag must name this version, optionally followed by such a suffix.
file(STRINGS "${source}/CMakeLists.txt" project_line REGEX "^project\\(Blood2 VERSION ")
string(REGEX REPLACE "^project\\(Blood2 VERSION ([0-9]+\\.[0-9]+\\.[0-9]+).*" "\\1" version "${project_line}")
if(NOT version MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "Cannot read the project version from CMakeLists.txt")
endif()
set(release "${version}")
if("$ENV{GITHUB_REF_TYPE}" STREQUAL "tag")
  set(tag "$ENV{GITHUB_REF_NAME}")
  string(REPLACE "." "\\." escaped "${version}")
  if(NOT tag MATCHES "^v${escaped}(-[0-9A-Za-z]+([.-][0-9A-Za-z]+)*)?$")
    message(FATAL_ERROR "Tag ${tag} does not match project version ${version} "
                        "(expected v${version} or v${version}-<suffix>, such as v${version}-bots.1)")
  endif()
  string(SUBSTRING "${tag}" 1 -1 release)
endif()
