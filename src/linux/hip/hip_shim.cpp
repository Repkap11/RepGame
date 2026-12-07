// libamdhip64 is dlopened on first use instead of being a NEEDED dep, so a
// HIP-built binary still launches (and mapgen/mesh fall back to CPU) on
// machines without the ROCm runtime installed. The .hip objects
// (map_gen.hip, mesh_gen.hip) bind to these stubs; each forwards via dlsym
// when the real library loaded and otherwise returns an error so
// supports_hip() reports no device. Declarations match the
// hip_runtime_api.h ABI but are local — the flatpak sandbox has no ROCm
// headers.

#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>

typedef int hipError_t;
typedef int hipMemcpyKind;
typedef void *hipStream_t;
struct dim3 {
    uint32_t x, y, z;
};
struct uint3 {
    uint32_t x, y, z;
};

// hipErrorNotInitialized — nonzero so every supports_/HIP_CHECK caller
// treats it as failure.
#define HIP_SHIM_ERR 3

static void *hip_lib( ) {
    // RTLD_NOW so a broken or partial ROCm install fails here — at the one
    // dlopen — instead of aborting on an unresolved symbol mid-run.
    static void *lib = dlopen( "libamdhip64.so.7", RTLD_NOW );
    return lib;
}

static void *hip_sym( const char *name ) {
    void *lib = hip_lib( );
    return lib ? dlsym( lib, name ) : nullptr;
}

extern "C" {

hipError_t hipGetDevice( int *deviceId ) {
    static auto real = (hipError_t (*)( int * ))hip_sym( "hipGetDevice" );
    return real ? real( deviceId ) : HIP_SHIM_ERR;
}

hipError_t hipGetLastError( ) {
    static auto real = (hipError_t (*)( ))hip_sym( "hipGetLastError" );
    return real ? real( ) : HIP_SHIM_ERR;
}

hipError_t hipDeviceSynchronize( ) {
    static auto real = (hipError_t (*)( ))hip_sym( "hipDeviceSynchronize" );
    return real ? real( ) : HIP_SHIM_ERR;
}

const char *hipGetErrorString( hipError_t err ) {
    static auto real = (const char *(*)( hipError_t ))hip_sym( "hipGetErrorString" );
    return real ? real( err ) : "libamdhip64.so.7 not loaded";
}

hipError_t hipMalloc( void **ptr, size_t size ) {
    static auto real = (hipError_t (*)( void **, size_t ))hip_sym( "hipMalloc" );
    return real ? real( ptr, size ) : HIP_SHIM_ERR;
}

hipError_t hipMemcpy( void *dst, const void *src, size_t sizeBytes, hipMemcpyKind kind ) {
    static auto real = (hipError_t (*)( void *, const void *, size_t, hipMemcpyKind ))hip_sym( "hipMemcpy" );
    return real ? real( dst, src, sizeBytes, kind ) : HIP_SHIM_ERR;
}

hipError_t hipMemset( void *dst, int value, size_t sizeBytes ) {
    static auto real = (hipError_t (*)( void *, int, size_t ))hip_sym( "hipMemset" );
    return real ? real( dst, value, sizeBytes ) : HIP_SHIM_ERR;
}

hipError_t hipLaunchKernel( const void *function_address, dim3 numBlocks, dim3 dimBlocks, void **args,
                            size_t sharedMemBytes, hipStream_t stream ) {
    static auto real = (hipError_t (*)( const void *, dim3, dim3, void **, size_t,
                                        hipStream_t ))hip_sym( "hipLaunchKernel" );
    return real ? real( function_address, numBlocks, dimBlocks, args, sharedMemBytes, stream )
                : HIP_SHIM_ERR;
}

hipError_t __hipPushCallConfiguration( dim3 gridDim, dim3 blockDim, size_t sharedMem, hipStream_t stream ) {
    static auto real = (hipError_t (*)( dim3, dim3, size_t, hipStream_t ))hip_sym( "__hipPushCallConfiguration" );
    return real ? real( gridDim, blockDim, sharedMem, stream ) : HIP_SHIM_ERR;
}

hipError_t __hipPopCallConfiguration( dim3 *gridDim, dim3 *blockDim, size_t *sharedMem, hipStream_t *stream ) {
    static auto real = (hipError_t (*)( dim3 *, dim3 *, size_t *,
                                        hipStream_t * ))hip_sym( "__hipPopCallConfiguration" );
    return real ? real( gridDim, blockDim, sharedMem, stream ) : HIP_SHIM_ERR;
}

void **__hipRegisterFatBinary( const void *data ) {
    static auto real = (void **(*)( const void * ))hip_sym( "__hipRegisterFatBinary" );
    return real ? real( data ) : nullptr;
}

void __hipRegisterFunction( void **modules, const void *hostFunction, char *deviceFunction,
                            const char *deviceName, unsigned int threadLimit, uint3 *tid, uint3 *bid,
                            dim3 *blockDim, dim3 *gridDim, int *wSize ) {
    static auto real = (void (*)( void **, const void *, char *, const char *, unsigned int, uint3 *,
                                  uint3 *, dim3 *, dim3 *, int * ))hip_sym( "__hipRegisterFunction" );
    if ( real ) {
        real( modules, hostFunction, deviceFunction, deviceName, threadLimit, tid, bid, blockDim, gridDim, wSize );
    }
}

void __hipUnregisterFatBinary( void **modules ) {
    static auto real = (void (*)( void ** ))hip_sym( "__hipUnregisterFatBinary" );
    if ( real ) {
        real( modules );
    }
}
}
