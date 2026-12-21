#include "state/RollingCorrection.h"
#include <initializer_list>
#include <unity.h>

void rollingCorrection()
{
    RollingCorrection stable;
    TEST_ASSERT_EQUAL_INT(0, stable.offsetTenths(360));
    for (uint16_t cutoff : {uint16_t{360}, uint16_t{347}})
    {
        stable.record(cutoff + 13, cutoff);
        TEST_ASSERT_EQUAL_INT_MESSAGE(13, stable.offsetTenths(360), "learn overshoot from the actual cutoff");
    }

    RollingCorrection noisy;
    for (int settled : {360, 362, 358, 361, 359})
        noisy.record(settled, 350);
    TEST_ASSERT_EQUAL_INT(10, noisy.offsetTenths(360));

    for (int outlier : {348, 400})
    {
        RollingCorrection window;
        for (int settled : {362, 362, 362, 362, outlier})
            window.record(settled, 350);
        TEST_ASSERT_EQUAL_INT_MESSAGE(12, window.offsetTenths(360), "a lone newest outlier cannot move a stable estimate");
    }

    RollingCorrection warmingUp;
    warmingUp.record(348, 350);
    warmingUp.record(360, 350);
    TEST_ASSERT_EQUAL_INT_MESSAGE(7, warmingUp.offsetTenths(360), "an undershoot counts as a zero sample, not an empty slot");
    warmingUp.record(399, 350);
    TEST_ASSERT_EQUAL_INT_MESSAGE(10, warmingUp.offsetTenths(360), "limit outliers as soon as three samples exist");

    RollingCorrection rising;
    RollingCorrection falling;
    for (int settled : {358, 358, 358, 370, 370})
        rising.record(settled, 350);
    for (int settled : {370, 370, 358, 358, 358})
        falling.record(settled, 350);
    TEST_ASSERT_EQUAL_INT(15, rising.offsetTenths(360));
    TEST_ASSERT_EQUAL_INT(10, falling.offsetTenths(360));
    rising.record(370, 350);
    TEST_ASSERT_EQUAL_INT_MESSAGE(18, rising.offsetTenths(360), "the sixth sample evicts the oldest");

    RollingCorrection capped;
    capped.record(INT32_MAX, 350);
    TEST_ASSERT_EQUAL_INT(50, capped.offsetTenths(204));
    TEST_ASSERT_EQUAL_INT(50, capped.offsetTenths(200));
    TEST_ASSERT_EQUAL_INT(49, capped.offsetTenths(199));
    TEST_ASSERT_EQUAL_INT(0, capped.offsetTenths(0));
    capped = {};
    TEST_ASSERT_EQUAL_INT(0, capped.offsetTenths(360));
}
