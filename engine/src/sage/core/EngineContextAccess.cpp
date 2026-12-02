#include "sage/core/EngineContext.h"
#include <stdexcept>

namespace sage {

EngineContext& EngineContext::Current() {
    if (!s_current)
        throw std::runtime_error(
            "EngineContext::Current: подсистема запрошена вне контекста движка "
            "(нет активного Application или ScopedEngineContext)");
    return *s_current;
}

} // namespace sage
