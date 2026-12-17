# Scope's brand art, embedded so nothing is read from disk at runtime: the
# Biltroy monogram's master and small-size SVGs (theme/brand), drawn as
# vector paths (Frame/ScopeBrand.h).
set(BILTROY_BRAND_DIR "${CMAKE_CURRENT_LIST_DIR}/../../theme/brand")
if(NOT TARGET BiltroyScopeArt)
    juce_add_binary_data(BiltroyScopeArt
        HEADER_NAME BiltroyScopeArt.h
        NAMESPACE   BiltroyScopeArt
        SOURCES     "${BILTROY_BRAND_DIR}/biltroy-mark.svg"
                    "${BILTROY_BRAND_DIR}/biltroy-mark-small.svg")
    set_target_properties(BiltroyScopeArt PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
endif()

function(biltroy_scope_art target)
    target_link_libraries(${target} PRIVATE BiltroyScopeArt)
endfunction()
