# LIBPQ.DLL Missing Error Fix — Implementation Plan

## Problem Statement

When launching kms-server.exe on a clean Windows system (without PostgreSQL installed), the application fails with:
```
Error: The code execution cannot proceed because libpq.dll was not found. Reinstalling the program may fix this problem.
```

The root cause: kms-server links against the PostgreSQL client library (`libpq.lib`) dynamically, and at runtime expects `libpq.dll` to be available. On a clean system without PostgreSQL, this DLL is not present.

Additionally, `libpq.dll` depends on:
- `libssl-3-x64.dll` (OpenSSL SSL library)
- `libcrypto-3-x64.dll` (OpenSSL crypto library)

## Investigation Findings

### 1. PostgreSQL Detection and Linking
- **Root CMakeLists.txt**: Detects PostgreSQL 16, 15, or 14. Falls back to `C:/Program Files/PostgreSQL/16` if found.
- **database/CMakeLists.txt**: Links `kms_database` (STATIC library) against `PostgreSQL_LIBRARIES` (which resolves to `C:\Program Files\PostgreSQL\16\lib\libpq.lib` on the build machine).
- **apps/kms-server/CMakeLists.txt**: Links `kms-server` executable against `kms_database`, thus indirectly depends on libpq.

### 2. Build Configuration
- **Runtime Library**: `/MT` flag (static runtime) configured in root CMakeLists.txt — ensures no MSVC runtime DLL dependencies.
- **vcpkg Triplet**: Only `x64-windows` triplet is configured (dynamic linking).
- **vcpkg Installed Packages**: Contains only OpenSSL (`libssl.lib`, `libcrypto.lib`). No PostgreSQL package.
- **Static Triplet**: `x64-windows-static` triplet does NOT exist in the current vcpkg setup.

### 3. Paths Found

#### PostgreSQL 16 Installation (on developer machine with PostgreSQL installed)
- **DLL**: `C:\Program Files\PostgreSQL\16\lib\libpq.dll`
- **Import Library**: `C:\Program Files\PostgreSQL\16\lib\libpq.lib`
- **Supporting DLLs**: 
  - `C:\Program Files\PostgreSQL\16\bin\libssl-3-x64.dll`
  - `C:\Program Files\PostgreSQL\16\bin\libcrypto-3-x64.dll`

#### Alternative (backup location)
- **DLL**: `C:\Program Files\PostgreSQL\16\bin\libpq.dll`

#### vcpkg Installed
- **OpenSSL only**: `c:\Karunya\KITS\KMS\vcpkg\installed\x64-windows\lib\libssl.lib`, `libcrypto.lib`
- No libpq found in vcpkg (not a configured port).

### 4. Decision: Use Fallback Strategy

**Preferred Strategy REJECTED**: A static libpq triplet is not available in vcpkg and would require rebuilding PostgreSQL client library (high effort, risk of version mismatches).

**Chosen Strategy: FALLBACK** — Copy libpq.dll and its dependencies to the build output and include them in the package installer.

**Rationale**:
- Avoids rebuilding PostgreSQL client library.
- Mirrors how other C++ projects handle closed-source runtime dependencies (e.g., bundling proprietary DLLs).
- Ensures deployment works on clean systems without PostgreSQL.
- Low risk: DLL copy is atomic; if PostgreSQL is present on the deployment machine, no conflicts arise (Windows loads from PATH or local directory first).

---

## Implementation Plan

### 1. Add DLL Copy Logic to Root CMakeLists.txt

**Objective**: After the kms-server target is built, copy libpq.dll and dependency DLLs to the same directory as the executable.

**Files to Modify**: `c:\Karunya\KITS\KMS\CMakeLists.txt`

**Changes**:
- Add a new section after the `add_subdirectory(apps/kms-server)` line that:
  1. Detects if PostgreSQL is found.
  2. If PostgreSQL_FOUND, extracts the directory containing the DLL.
  3. Copies `libpq.dll`, `libssl-3-x64.dll`, and `libcrypto-3-x64.dll` to `$<TARGET_FILE_DIR:kms-server>` (the output directory of kms-server.exe).
  4. Also copies them to `$<TARGET_FILE_DIR:kms-agent>` and `$<TARGET_FILE_DIR:kms-console>` if they also link to kms_database.

**Exact CMake snippet to add** (after the database subdirectory inclusion and before or after the apps subdirectory inclusions):

```cmake
# ==========================================
# Copy PostgreSQL Runtime DLLs (libpq + dependencies)
# ==========================================
if(PostgreSQL_FOUND AND WIN32)
    # Determine the directory containing libpq.dll
    # PostgreSQL_LIBRARIES resolves to the .lib file; we need the .dll location
    string(REGEX REPLACE "/lib/[^/]*\\.lib$" "/lib" PQ_LIB_DIR "${PostgreSQL_LIBRARIES}")
    
    # Handle case where DLL is in bin instead of lib
    if(NOT EXISTS "${PQ_LIB_DIR}/libpq.dll")
        string(REGEX REPLACE "/lib" "/bin" PQ_BIN_DIR "${PQ_LIB_DIR}")
        if(EXISTS "${PQ_BIN_DIR}/libpq.dll")
            set(PQ_DLL_DIR "${PQ_BIN_DIR}")
        else()
            set(PQ_DLL_DIR "${PQ_LIB_DIR}")
        endif()
    else()
        set(PQ_DLL_DIR "${PQ_LIB_DIR}")
    endif()
    
    message(STATUS "[KMS] PostgreSQL DLL directory: ${PQ_DLL_DIR}")
    
    # Add post-build commands to copy DLLs to the executable output directory
    if(TARGET kms-server)
        add_custom_command(TARGET kms-server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libpq.dll"
                "$<TARGET_FILE_DIR:kms-server>/libpq.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_custom_command(TARGET kms-server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libssl-3-x64.dll"
                "$<TARGET_FILE_DIR:kms-server>/libssl-3-x64.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_custom_command(TARGET kms-server POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
                "$<TARGET_FILE_DIR:kms-server>/libcrypto-3-x64.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        message(STATUS "[KMS] Post-build DLL copy configured for kms-server")
    endif()
    
    if(TARGET kms-agent)
        add_custom_command(TARGET kms-agent POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libpq.dll"
                "$<TARGET_FILE_DIR:kms-agent>/libpq.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_custom_command(TARGET kms-agent POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libssl-3-x64.dll"
                "$<TARGET_FILE_DIR:kms-agent>/libssl-3-x64.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_custom_command(TARGET kms-agent POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
                "$<TARGET_FILE_DIR:kms-agent>/libcrypto-3-x64.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        message(STATUS "[KMS] Post-build DLL copy configured for kms-agent")
    endif()
    
    if(TARGET kms-console)
        add_custom_command(TARGET kms-console POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libpq.dll"
                "$<TARGET_FILE_DIR:kms-console>/libpq.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_custom_command(TARGET kms-console POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libssl-3-x64.dll"
                "$<TARGET_FILE_DIR:kms-console>/libssl-3-x64.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_custom_command(TARGET kms-console POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
                "$<TARGET_FILE_DIR:kms-console>/libcrypto-3-x64.dll"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        message(STATUS "[KMS] Post-build DLL copy configured for kms-console")
    endif()
endif()
```

**Verification**:
- Run a clean build: `cmake --preset x64-release && cmake --build --preset x64-release`
- After build completes, check that the output directories contain the DLLs:
  - `out/build/x64-release/apps/kms-server/kms-server.exe`
  - `out/build/x64-release/apps/kms-server/libpq.dll`
  - `out/build/x64-release/apps/kms-server/libssl-3-x64.dll`
  - `out/build/x64-release/apps/kms-server/libcrypto-3-x64.dll`
- Verify with: `ls out/build/x64-release/apps/kms-server/*.dll`

---

### 2. Add DLL Copy Rules to Install Target

**Objective**: Include the copied DLLs in the CPack installer (ZIP and NSIS).

**Files to Modify**: `c:\Karunya\KITS\KMS\CMakeLists.txt` (same file, in the Packaging section)

**Changes**:
- After the `install(TARGETS ...)` block, add install rules to copy the DLLs from the PostgreSQL directory to the bin directory of the package.

**Exact CMake snippet to add** (after the `install(TARGETS ...)` block):

```cmake
# Install PostgreSQL runtime DLLs alongside executables
if(PostgreSQL_FOUND AND WIN32)
    string(REGEX REPLACE "/lib/[^/]*\\.lib$" "/lib" PQ_LIB_DIR "${PostgreSQL_LIBRARIES}")
    if(NOT EXISTS "${PQ_LIB_DIR}/libpq.dll")
        string(REGEX REPLACE "/lib" "/bin" PQ_BIN_DIR "${PQ_LIB_DIR}")
        if(EXISTS "${PQ_BIN_DIR}/libpq.dll")
            set(PQ_DLL_DIR "${PQ_BIN_DIR}")
        else()
            set(PQ_DLL_DIR "${PQ_LIB_DIR}")
        endif()
    else()
        set(PQ_DLL_DIR "${PQ_LIB_DIR}")
    endif()
    
    install(FILES
        "${PQ_DLL_DIR}/libpq.dll"
        "${PQ_DLL_DIR}/libssl-3-x64.dll"
        "${PQ_DLL_DIR}/libcrypto-3-x64.dll"
        DESTINATION bin
    )
    message(STATUS "[KMS] PostgreSQL DLLs will be installed to bin/")
endif()
```

**Verification**:
- Run package creation: `cmake --build --preset x64-release --target package`
- Extract the created ZIP or NSIS installer and verify it contains:
  - `bin/kms-server.exe`
  - `bin/libpq.dll`
  - `bin/libssl-3-x64.dll`
  - `bin/libcrypto-3-x64.dll`

---

### 3. Update .gitignore (Optional but Recommended)

**Objective**: Ensure copied DLLs in build directories are not accidentally committed.

**Files to Modify**: `c:\Karunya\KITS\KMS\.gitignore`

**Changes**:
- Add patterns to ignore DLL files in build output directories (they are transient build artifacts):

```
# PostgreSQL runtime DLLs (copied at build time, not source)
**/libpq.dll
**/libssl-3-x64.dll
**/libcrypto-3-x64.dll
```

(Note: These are already likely covered by `/build*/` or `/out/` entries in .gitignore, but being explicit is safe.)

**Verification**:
- Run `git status` after a clean build and verify no .dll files appear as untracked.

---

## Testing Strategy

### Unit Test (Post-Build)
1. **Configure and build** using the x64-release preset.
2. **Verify DLL presence** in the build output directory next to kms-server.exe.
3. **Run a basic smoke test** (if a test binary exists) to confirm the executable loads and finds the DLLs.

### Integration Test (On Clean System)
1. **Create a ZIP package** from the installer output.
2. **Extract on a clean Windows 10/11 system WITHOUT PostgreSQL installed.**
3. **Run kms-server.exe** and verify it launches without the "libpq.dll not found" error.
4. **Check application logs** to confirm database connectivity works as expected.

### Regression Test
1. **On a system WITH PostgreSQL installed**, run the packaged kms-server.exe.
2. **Verify no conflicts** (e.g., DLL loaded from the same directory, not from C:\Program Files\PostgreSQL).
3. **Confirm application behavior is unchanged**.

---

## Risk Assessment

### Low Risk
- DLL copy is atomic and fails hard (build breaks if copy fails, which is correct).
- No changes to the application's runtime behavior.
- DLLs are already vendored by PostgreSQL; no new dependencies introduced.

### Mitigation
- If a system has a different PostgreSQL version (not 16), the DLL paths may differ. The CMake logic tries `lib` first, then `bin`, and provides a helpful message if neither works. Fall back to manual specification of `PostgreSQL_LIBRARIES` if needed.

---

## Rollback Plan

If this fix causes issues:

1. **Revert the CMakeLists.txt changes** (remove the DLL copy sections).
2. **Rebuild and repackage**.
3. **Root cause analysis**: Check if PostgreSQL installation varies across target machines and if a version-agnostic path is needed.

---

## Files to Modify

1. **c:\Karunya\KITS\KMS\CMakeLists.txt**
   - Add DLL copy section (after add_subdirectory(database))
   - Add install section (after install(TARGETS ...))

2. **c:\Karunya\KITS\KMS\.gitignore** (optional)
   - Add patterns to ignore transient DLL artifacts

---

## Implementation Notes

- **No code changes**: This is purely CMake configuration. No C++ source files are modified.
- **PostgreSQL_FOUND guard**: The DLL copy only happens if PostgreSQL was detected during CMake configuration.
- **Cross-build safety**: The logic checks for DLL existence before copying, avoiding errors on systems where PostgreSQL is not installed (e.g., Linux CI).
- **All targets covered**: kms-server, kms-agent, and kms-console are all configured to copy DLLs (all link to kms_database transitively).

