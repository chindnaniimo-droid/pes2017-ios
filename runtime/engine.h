#pragma once
#include "diagnostics.h"
// The predicate waits every engine stall ends in. predicate_waits.cpp is not part
// of this source tree, so the report is a no-op in every build (a build with
// diagnostics on failed to link on its missing definition).
namespace engine
{
    inline void ReportPredicateWaits() {}
}
