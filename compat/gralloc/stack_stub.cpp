#include <utils/CallStack.h>

namespace android {

CallStack::CallStack()
{
}

CallStack::CallStack(const char* logtag, int32_t ignoreDepth, int32_t maxDepth)
{
    (void) logtag;
    (void) ignoreDepth;
    (void) maxDepth;
}

CallStack::~CallStack()
{
}

}
