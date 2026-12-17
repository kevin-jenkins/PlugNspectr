# Scope's brand art, embedded so nothing is read from disk at runtime: the
# Biltroy monogram as SVG, drawn as vector paths (Frame/ScopeBrand.h).
set(BILTROY_SCOPE_ART_DIR "${CMAKE_CURRENT_LIST_DIR}")
if(NOT TARGET BiltroyScopeArt)
    juce_add_binary_data(BiltroyScopeArt
        HEADER_NAME BiltroyScopeArt.h
        NAMESPACE   BiltroyScopeArt
        SOURCES     "${BILTROY_SCOPE_ART_DIR}/biltroy-mark.svg")
    set_target_properties(BiltroyScopeArt PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
endif()

function(biltroy_scope_art target)
    target_link_libraries(${target} PRIVATE BiltroyScopeArt)
endfunction()
