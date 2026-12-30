# JUCE 9.0.6 reads the last point of a normal parameter queue. Forward that
# point's Program index while keeping the native Program List and ParamID.
# When updating JUCE, review this branch and run mgstc_vst3_program_change_tests
# and the DAW Program Change checks against the updated product module.
function(mgstc_enable_vst3_program_change)
    set(wrapper_target juce_audio_plugin_client_VST3)
    set(wrapper_name juce_audio_plugin_client_VST3.cpp)
    set(original "${juce_SOURCE_DIR}/modules/juce_audio_plugin_client/${wrapper_name}")
    get_target_property(sources ${wrapper_target} INTERFACE_SOURCES)
    if(NOT original IN_LIST sources)
        message(FATAL_ERROR "JUCE VST3 wrapper source registration changed. Review the Program Change route.")
    endif()

    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}")
    file(READ "${original}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    string(SHA256 digest "${source}")
    if(NOT digest STREQUAL "85f353349c0e072f09a917f9a40f77075beca5e05b424c152bdfccd05e2fc259")
        message(FATAL_ERROR "Pinned JUCE VST3 wrapper changed. Review and revalidate the Program Change route.")
    endif()

    set(old [=[                    if (auto* param = comPluginInstance->getParamForVSTParamID (vstParamID))
                        setValueAndNotifyIfChanged (*param, (float) change->value);]=])
    set(new [=[                    if (auto* param = comPluginInstance->getParamForVSTParamID (vstParamID))
                    {
                        if (vstParamID == comPluginInstance->getProgramParamID()
                            && param == comPluginInstance->getProgramParameter())
                        {
                            const auto count = pluginInstance->getNumPrograms();
                            const auto value = change->value;
                            if (count < 2 || count > 128 || ! (value >= 0.0 && value <= 1.0))
                                continue;

                            // A request for the committed index can supersede a pending switch.
                            pluginInstance->setCurrentProgram (roundToInt (value * (count - 1)));
                            continue; // No listener dispatch from the audio callback.
                        }

                        setValueAndNotifyIfChanged (*param, (float) change->value);
                    }]=])
    string(FIND "${source}" "${old}" match)
    if(match EQUAL -1)
        message(FATAL_ERROR "JUCE VST3 Program Change insertion point is missing.")
    endif()
    string(REPLACE "${old}" "${new}" source "${source}")

    # The confirmed slot can still have a different, pending successor.
    set(controller_old [=[            if (programValue != owner.getCurrentProgram())
                owner.setCurrentProgram (programValue);]=])
    string(FIND "${source}" "${controller_old}" controller_match)
    if(controller_match EQUAL -1)
        message(FATAL_ERROR "JUCE Controller Program selection changed. Review re-selection.")
    endif()
    string(REPLACE "${controller_old}" "            owner.setCurrentProgram (programValue);" source "${source}")

    # Compile a copy from the build tree. Keep FetchContent's checkout intact.
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/mgstc-juce-vst3/${wrapper_name}")
    file(CONFIGURE OUTPUT "${generated}" CONTENT "${source}" @ONLY NEWLINE_STYLE LF)
    list(REMOVE_ITEM sources "${original}")
    list(APPEND sources "${generated}")
    set_property(TARGET ${wrapper_target} PROPERTY INTERFACE_SOURCES "${sources}")
endfunction()

mgstc_enable_vst3_program_change()
