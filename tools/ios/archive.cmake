# The iOS store build of a wb_add_app app (R-ios-archive, R-ios-signing), run by the targets
# <t>_xcarchive (MODE=archive) and <t>_ipa (MODE=ipa) that wb_add_app adds on iOS:
#
#   cmake -DMODE=archive|ipa -DPROJECT=<build>/<project>.xcodeproj -DSCHEME=<t>
#         -DARCHIVE=<build>/packages/<t>.xcarchive -DIPA=<build>/packages/<t>.ipa
#         -DWORK=<build>/wb-ios-archive/<t> [-DTEAM=<id>] [-DPROFILE=<name>] [-DBUNDLE_ID=<id>]
#         [-DEXPORT_OPTIONS=<ExportOptions.plist>] -P archive.cmake
#
# MODE=archive: `xcodebuild archive` of the scheme <t>, Release, for generic/platform=iOS, into
#   ARCHIVE (an old one is removed first). The nested xcodebuild has its own derived data, OBJROOT
#   and SYMROOT under WORK, so it shares no build database with the outer build that runs this
#   script. Without TEAM it is unsigned (CODE_SIGNING_ALLOWED=NO); with TEAM the project's signing
#   settings apply, and automatic signing (no PROFILE) passes -allowProvisioningUpdates.
# MODE=ipa: without TEAM, IPA is a zip of Payload/<t>.app from the archive; with TEAM it is the
#   .ipa of `xcodebuild -exportArchive` with EXPORT_OPTIONS (written by wb_add_app), exported into
#   WORK/export.
#
# xcodebuild runs in a clean environment (env -i, keeping PATH, HOME, USER, LOGNAME, SHELL,
# TMPDIR, LANG, LC_ALL and DEVELOPER_DIR when set): run from an Xcode build phase, this script
# inherits the outer build's settings (SDKROOT, ARCHS, CONFIGURATION, OBJROOT, ...) as environment
# variables, which xcodebuild would read as build settings. The command line is printed before it
# runs; it holds no secret (certificates live in the keychain). XCODEBUILD overrides the tool.
cmake_minimum_required(VERSION 3.30)

function(_wb_fail)
  string(JOIN "" _text ${ARGN})
  message(FATAL_ERROR "archive.cmake: ${_text}")
endfunction()

if(NOT MODE STREQUAL "archive" AND NOT MODE STREQUAL "ipa")
  _wb_fail("MODE must be archive or ipa (got '${MODE}')")
endif()
foreach(_var IN ITEMS SCHEME ARCHIVE WORK)
  if("${${_var}}" STREQUAL "")
    _wb_fail("${_var} is required")
  endif()
endforeach()
if(MODE STREQUAL "archive" AND "${PROJECT}" STREQUAL "")
  _wb_fail("PROJECT is required for MODE=archive")
endif()
if(MODE STREQUAL "ipa" AND "${IPA}" STREQUAL "")
  _wb_fail("IPA is required for MODE=ipa")
endif()
if(MODE STREQUAL "ipa" AND NOT "${TEAM}" STREQUAL "" AND NOT EXISTS "${EXPORT_OPTIONS}")
  _wb_fail("TEAM is set, so the .ipa is exported, but EXPORT_OPTIONS ('${EXPORT_OPTIONS}') is "
           "not an existing file")
endif()

# The xcodebuild call, in a clean environment (see the top).
function(_wb_xcodebuild)
  if(NOT XCODEBUILD)
    find_program(XCODEBUILD xcodebuild)
    if(NOT XCODEBUILD)
      _wb_fail("xcodebuild was not found (Xcode's command-line tools are needed)")
    endif()
  endif()
  find_program(_wb_env env PATHS /usr/bin /bin NO_DEFAULT_PATH)
  if(NOT _wb_env)
    _wb_fail("env was not found in /usr/bin or /bin")
  endif()
  set(_wb_keep "")
  foreach(_wb_name IN ITEMS PATH HOME USER LOGNAME SHELL TMPDIR LANG LC_ALL DEVELOPER_DIR)
    if(DEFINED ENV{${_wb_name}})
      list(APPEND _wb_keep "${_wb_name}=$ENV{${_wb_name}}")
    endif()
  endforeach()
  set(_wb_shown "xcodebuild")
  foreach(_wb_arg IN LISTS ARGN)
    if(_wb_arg MATCHES "[ \"]")
      string(APPEND _wb_shown " \"${_wb_arg}\"")
    else()
      string(APPEND _wb_shown " ${_wb_arg}")
    endif()
  endforeach()
  message(STATUS "+ ${_wb_shown}")
  execute_process(COMMAND "${_wb_env}" -i ${_wb_keep} "${XCODEBUILD}" ${ARGN} RESULT_VARIABLE _wb_rc)
  if(NOT _wb_rc EQUAL 0)
    # The caller may name a directory (_wb_list_on_failure) whose listing, two levels deep,
    # makes the failure diagnosable from a CI log: `ls -la` shows symbolic links and their
    # targets without following them, so a dangling one is visible.
    if(NOT "${_wb_list_on_failure}" STREQUAL "")
      message(STATUS "archive.cmake: ${_wb_list_on_failure} after the failure:")
      if(IS_DIRECTORY "${_wb_list_on_failure}")
        file(GLOB _wb_subdirs LIST_DIRECTORIES true "${_wb_list_on_failure}/*")
        set(_wb_dirs "${_wb_list_on_failure}")
        foreach(_wb_sub IN LISTS _wb_subdirs)
          if(IS_DIRECTORY "${_wb_sub}" AND NOT IS_SYMLINK "${_wb_sub}")
            list(APPEND _wb_dirs "${_wb_sub}")
          endif()
        endforeach()
        execute_process(COMMAND ls -la ${_wb_dirs})
      else()
        message(STATUS "  (it does not exist)")
      endif()
    endif()
    _wb_fail("xcodebuild failed (${_wb_rc}): ${_wb_shown}")
  endif()
endfunction()

set(_wb_auto_provisioning "")
if(NOT "${TEAM}" STREQUAL "" AND "${PROFILE}" STREQUAL "")
  set(_wb_auto_provisioning -allowProvisioningUpdates)
endif()

if(MODE STREQUAL "archive")
  file(REMOVE_RECURSE "${ARCHIVE}")
  get_filename_component(_wb_dir "${ARCHIVE}" DIRECTORY)
  file(MAKE_DIRECTORY "${_wb_dir}" "${WORK}")
  set(_wb_signing "")
  if("${TEAM}" STREQUAL "")
    set(_wb_signing CODE_SIGNING_ALLOWED=NO)
  endif()
  # At its end, `xcodebuild archive` opens ArchiveIntermediates/<scheme>/BuildProductsPath, a
  # symbolic link it makes to the SYMROOT products directory, <SYMROOT>/Release-iphoneos. CMake's
  # Xcode project gives every target an absolute CONFIGURATION_BUILD_DIR in the outer build tree,
  # so nothing is ever built into that directory and xcodebuild never creates it: the link dangles
  # and the archive fails ("BuildProductsPath couldn't be opened"). Creating the directory first
  # makes the link resolve; OBJROOT, SYMROOT and the derived data stay separate from the outer build.
  file(MAKE_DIRECTORY "${WORK}/sym/Release-iphoneos")
  set(_wb_list_on_failure "${WORK}/ArchiveIntermediates/${SCHEME}")
  _wb_xcodebuild(archive -project "${PROJECT}" -scheme "${SCHEME}" -configuration Release
    -destination generic/platform=iOS -archivePath "${ARCHIVE}" -derivedDataPath "${WORK}"
    "OBJROOT=${WORK}/obj" "SYMROOT=${WORK}/sym" ${_wb_signing} ${_wb_auto_provisioning})
  if(NOT IS_DIRECTORY "${ARCHIVE}/Products/Applications/${SCHEME}.app")
    _wb_fail("xcodebuild archive succeeded but ${ARCHIVE}/Products/Applications/${SCHEME}.app "
             "does not exist")
  endif()
  message(STATUS "archive.cmake: ${ARCHIVE}")
  return()
endif()

# MODE=ipa
set(_wb_app "${ARCHIVE}/Products/Applications/${SCHEME}.app")
if(NOT IS_DIRECTORY "${_wb_app}")
  _wb_fail("${_wb_app} does not exist (build <target>_xcarchive first)")
endif()
file(REMOVE "${IPA}")
get_filename_component(_wb_dir "${IPA}" DIRECTORY)
file(MAKE_DIRECTORY "${_wb_dir}")
if("${TEAM}" STREQUAL "")
  # Unsigned: Payload/<t>.app, zipped. file(COPY) keeps permissions and symbolic links.
  set(_wb_stage "${WORK}/ipa")
  file(REMOVE_RECURSE "${_wb_stage}")
  file(MAKE_DIRECTORY "${_wb_stage}/Payload")
  file(COPY "${_wb_app}" DESTINATION "${_wb_stage}/Payload")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E tar cf "${IPA}" --format=zip Payload
    WORKING_DIRECTORY "${_wb_stage}" RESULT_VARIABLE _wb_rc)
  if(NOT _wb_rc EQUAL 0)
    _wb_fail("zipping ${_wb_stage}/Payload into ${IPA} failed (${_wb_rc})")
  endif()
else()
  set(_wb_export "${WORK}/export")
  file(REMOVE_RECURSE "${_wb_export}")
  _wb_xcodebuild(-exportArchive -archivePath "${ARCHIVE}" -exportPath "${_wb_export}"
    -exportOptionsPlist "${EXPORT_OPTIONS}" ${_wb_auto_provisioning})
  file(GLOB _wb_ipas "${_wb_export}/*.ipa")
  list(LENGTH _wb_ipas _wb_n)
  if(NOT _wb_n EQUAL 1)
    _wb_fail("expected one .ipa in ${_wb_export}, found ${_wb_n}: ${_wb_ipas}")
  endif()
  file(COPY_FILE "${_wb_ipas}" "${IPA}")
endif()
message(STATUS "archive.cmake: ${IPA}")
