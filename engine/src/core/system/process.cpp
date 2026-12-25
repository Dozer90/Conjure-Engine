#include "conjure/core/process.h"

#include "core/system/system_internal.h"

using namespace conjure::core;

/*===========================================================================*/
/*===========================================================================*/
// Public methods (constructors, destructor and the platform state live in process_<platform>.cpp)

result<process_result> process::run(const process_desc &desc, const std::stop_token &stop) {
    CONJURE_TRY_ASSIGN(process child, start(desc));
    // A stop requested while the child was starting calls back here at once.
    const std::stop_callback killOnStop(stop, [&child]() {
        child.kill();
    });
    return child.wait();
}
