#include <stdio.h>
#include "physical_algorithm.h"
#ifdef _WIN32
#include <windows.h>
#endif
// 模拟心率变化序列：平稳→快速升高→异常高危→慢慢回落
int test_heart_rate[] = {
    75,76,74,77,80,85,92,100,110,122,130,135,
    128,120,105,90,82,78,75
};

int main(void)
{
    // 强制Windows终端UTF8编码，中文表头100%正常显示无乱码

    #ifdef _WIN32
    SetConsoleOutputCP(65001);
    #endif

    PhysicField field;
    // 初始化基础安全阈值
    phy_field_init(&field, 100.0f);

    printf("心率\t一阶速度\t二阶加速度\t积分能量\t报警等级\r\n");

    // 遍历模拟心率数据计算
    for(int i=0;i<sizeof(test_heart_rate)/4;i++)
    {
        phy_field_update(&field, test_heart_rate[i]);
        uint8_t level = phy_watchdog_judge(&field);

        printf("%d\t%.2f\t\t%.2f\t\t%.2f\t\t%d\r\n",
                test_heart_rate[i],
                field.dot1,
                field.dot2,
                field.integral,
                level);
    }
    system("pause");

    return 0;
}