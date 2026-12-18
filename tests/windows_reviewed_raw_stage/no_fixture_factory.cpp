#include "core/recording/windows_raw_stage.hpp"

// Compile outside either engineering fixture definition. The platform's
// byte staging primitive exposes no raw-directory factory to product code.
template<class T> concept RawFactory = requires(HANDLE h) { T::open(h); };
template<class T> concept Defined = requires { sizeof(T); };
namespace st=voxgleam::recording::windows_raw_stage;
static_assert(!RawFactory<st::StagedFile> && !RawFactory<st::detail::FixtureRawHandleAccess>);
static_assert(!Defined<st::detail::IntegratedDirectoryStage>);
