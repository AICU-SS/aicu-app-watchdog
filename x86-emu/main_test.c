/*
 * main_test.c - 判决核轨迹演示（x86）
 *
 * 喂入一条模拟心率序列，打印判决核的内部状态轨迹。
 * 断言式测试见 test_s0.c；本文件只做可视化演示。
 *
 * 构建：
 *   gcc -std=c11 -I../firmware/inc main_test.c ../firmware/src/wd_physic.c \
 *       -o main_test && ./main_test
 */

#include <stdio.h>

#include "wd_physic.h"

/* 模拟心率变化序列：平稳→快速升高→异常高危→慢慢回落→持续平稳 */
static const int test_heart_rate[] = {
    75, 76, 74, 77, 80, 85, 92, 100, 110, 122, 130, 135,
    128, 120, 105, 90, 82, 78, 75,
    75, 75, 75, 75, 75, 75, 75, 75, 75, 75, 75, 75
};

int main(void)
{
    wd_physic_params_t params;
    wd_physic_field_t field;

    wd_physic_params_default(&params);
    if (wd_physic_init(&field, 100.0f) != WD_OK) {
        return 1;
    }

    printf("frame\thr\tdot1\tdot2\tintegral\tthreshold\tbelow\tlevel\n");

    for (size_t i = 0;
         i < sizeof(test_heart_rate) / sizeof(test_heart_rate[0]);
         i++) {
        if (wd_physic_update(&field, test_heart_rate[i], &params) != WD_OK) {
            continue;
        }
        (void)wd_physic_judge(&field, &params);

        printf("%u\t%d\t%.2f\t%.2f\t%.2f\t\t%.2f\t\t%u\t%u\n",
               (unsigned)(i + 1),
               test_heart_rate[i],
               field.dot1,
               field.dot2,
               field.integral,
               field.threshold,
               field.below_frames,
               field.alarm_level);
    }

    return 0;
}
