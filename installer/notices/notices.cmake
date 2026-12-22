# Writes THIRD-PARTY-NOTICES.txt: the credits and licences for everything built into Crucible.
#   cd_write_notices(<out file> <JUCE source dir> <Tracktion Engine source dir>)
# The upstream licence files are read from the exact JUCE and Tracktion Engine checkouts being built, so the notices
# follow the pinned commits. Texts the upstream projects don't ship as files live next to this script.

function(_cd_notice_append out title file)
    file(READ "${file}" _text)
    file(APPEND "${out}" "\n\n================================================================================\n${title}\n================================================================================\n\n${_text}")
endfunction()

function(cd_write_notices out juce_dir te_dir)
    set(_here "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    file(WRITE "${out}" [=[CDMC Crucible: credits and third-party notices
Castle Danger Music Company, castledangermusic.com

Crucible is free software under the GNU General Public License, version 3 (LICENSE.txt). Its complete source code
is at https://github.com/etoney/cd_daw.

Crucible is built on:

  Tracktion Engine, copyright Tracktion Software Corporation, used under the GNU General Public License,
  version 3. https://github.com/Tracktion/tracktion_engine
  (Crucible's build changes one line of the engine: renders that aren't real time skip the engine's warm-up wait.
  The change is made by CMakeLists.txt in Crucible's source.)

  JUCE, copyright Raw Material Software Limited, used under the GNU Affero General Public License, version 3.
  https://github.com/juce-framework/JUCE

They include code from other open-source projects, credited below with their licences: SoundTouch
(Olli Parviainen, LGPL 2.1), libsamplerate (Erik de Castro Lopo, BSD), Airwindows (Chris Johnson, MIT),
Signalsmith Stretch, choc, crill and the libraries bundled with JUCE (among them zlib, libpng, Ogg Vorbis, FLAC,
HarfBuzz, SheenBidi and the VST3 SDK).

Crucible's Overlord is installed with uv (Astral Software Inc., MIT or Apache 2.0), which sets up its Python and
libraries. https://github.com/astral-sh/uv

Thank you to everyone who made them.
]=])

    _cd_notice_append("${out}" "Tracktion Engine licence" "${te_dir}/LICENSE.md")
    _cd_notice_append("${out}" "JUCE licence" "${juce_dir}/LICENSE.md")
    _cd_notice_append("${out}" "GNU Affero General Public License, version 3 (JUCE)" "${_here}/AGPL-3.0.txt")
    _cd_notice_append("${out}" "SoundTouch (in Tracktion Engine)" "${_here}/soundtouch.txt")
    _cd_notice_append("${out}" "libsamplerate (in Tracktion Engine)" "${_here}/libsamplerate.txt")
    _cd_notice_append("${out}" "Airwindows (in Tracktion Engine)" "${_here}/airwindows.txt")

    _cd_notice_append("${out}" "uv (in Crucible's Overlord)" "${_here}/uv.txt")

    # every licence file the two projects ship with their bundled code, except parts Crucible doesn't build
    # (plug-in formats it doesn't make, the web view, Android's audio, ASIO and LV2 hosting)
    set(_found "")
    foreach(_root "${te_dir}/modules" "${juce_dir}/modules")
        file(GLOB_RECURSE _files LIST_DIRECTORIES false
             "${_root}/*[Ll][Ii][Cc][Ee][Nn][CcSs][Ee]*" "${_root}/*[Cc][Oo][Pp][Yy][Ii][Nn][Gg]*")
        list(APPEND _found ${_files})
    endforeach()
    list(SORT _found)
    foreach(_f IN LISTS _found)
        if(_f MATCHES "/juce_audio_plugin_client/|/webview-interop/|/oboe/|/asio/|/LV2_SDK/|/doctest/|\\.(h|hpp|c|cpp|mm|js|ts)$")
            continue()
        endif()
        file(RELATIVE_PATH _rel "${juce_dir}" "${_f}")
        if(_rel MATCHES "^\\.\\.")
            file(RELATIVE_PATH _rel "${te_dir}" "${_f}")
            set(_rel "Tracktion Engine: ${_rel}")
        else()
            set(_rel "JUCE: ${_rel}")
        endif()
        _cd_notice_append("${out}" "${_rel}" "${_f}")
    endforeach()
endfunction()
