# Keep the NVENC API compatible with the Windows 551.76 driver series and newer.
vcpkg_from_github(
    OUT_SOURCE_PATH source
    REPO FFmpeg/nv-codec-headers
    REF "n${VERSION}"
    SHA512 dd2f1c7ff54890016ab17500449620cdf3690aa1d34dec78f1b27bdc0d51ec1335a66fda5942ddb43e1a1310de95874aef5232a1e676c21882fae08472d17808
)

file(INSTALL "${source}/include" DESTINATION "${CURRENT_PACKAGES_DIR}")
file(READ "${source}/ffnvcodec.pc.in" pkgconfig)
string(REPLACE "@@PREFIX@@" "\${pcfiledir}/../.." pkgconfig "${pkgconfig}")
file(WRITE "${CURRENT_PACKAGES_DIR}/lib/pkgconfig/ffnvcodec.pc" "${pkgconfig}")
if(NOT VCPKG_BUILD_TYPE)
    string(REPLACE "\${pcfiledir}/../.." "\${pcfiledir}/../../.." pkgconfig "${pkgconfig}")
    file(WRITE "${CURRENT_PACKAGES_DIR}/debug/lib/pkgconfig/ffnvcodec.pc" "${pkgconfig}")
endif()
vcpkg_install_copyright(FILE_LIST "${source}/include/ffnvcodec/dynlink_nvcuvid.h")
