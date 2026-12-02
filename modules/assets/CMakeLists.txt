astral_fetch_cgltf()
astral_fetch_stb()

astral_add_module(
    NAME assets
    ALIAS Assets
    SOURCES
        src/apak.cpp
        src/vfs.cpp
        src/asset_meta.cpp
        src/asset_cache.cpp
        src/image_loader.cpp
        src/mesh_geometry.cpp
        src/gltf_helpers.cpp
        src/gltf_importer.cpp
    PUBLIC_DEPS
        Astral::Core
    PRIVATE_VENDOR_DEPS
        cgltf_headers
        stb_headers
)

astral_add_test(
    NAME assets_unit_tests
    LABEL unit
    SOURCES
        tests/test_assets.cpp
    DEPS
        Astral::Assets
)
