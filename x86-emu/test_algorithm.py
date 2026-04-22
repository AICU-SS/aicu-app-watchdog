# 模拟物理算法的Python实现

class PhysicField:
    def __init__(self):
        self.phi = 0.0        # 当前心率
        self.phi_1 = 0.0      # 上一时刻心率
        self.phi_2 = 0.0      # 上两时刻心率
        self.dot1 = 0.0        # 一阶导数（变化速度）
        self.dot2 = 0.0        # 二阶导数（变化加速度）
        self.integral = 0.0    # 积分累积（异常持续能量）
        self.threshold = 0.0   # 动态阈值 θ(t)
        self.alarm_level = 0   # 报警等级 0=正常 1=预警 2=报警

# 积分系数
INTEGRAL_K = 0.8

# 动态阈值学习率
THETA_LEARN = 0.05

# 最大积分上限
INTEGRAL_MAX = 50.0

def phy_field_init(field, base_threshold):
    field.phi = 0.0
    field.phi_1 = 0.0
    field.phi_2 = 0.0
    field.dot1 = 0.0
    field.dot2 = 0.0
    field.integral = 0.0
    field.threshold = base_threshold
    field.alarm_level = 0

def phy_field_update(field, new_heart_rate):
    # 历史数据移位
    field.phi_2 = field.phi_1
    field.phi_1 = field.phi
    field.phi = new_heart_rate

    # 一阶导数（变化率）
    field.dot1 = field.phi - field.phi_1

    # 二阶导数（加速度）
    field.dot2 = field.dot1 - (field.phi_1 - field.phi_2)

    # 积分：累积异常偏差
    error = field.phi - field.threshold
    if error > 0:
        field.integral += error * INTEGRAL_K
        if field.integral > INTEGRAL_MAX:
            field.integral = INTEGRAL_MAX
    else:
        # 心率回落，积分缓慢衰减
        field.integral *= 0.9
        if field.integral < 0:
            field.integral = 0

    # 动态阈值缓慢跟随心率
    field.threshold += THETA_LEARN * (field.phi - field.threshold)

def phy_watchdog_judge(field):
    # 预警条件
    if field.phi > field.threshold and field.integral > 10:
        field.alarm_level = 1

    # 报警条件
    if field.integral > 25:
        field.alarm_level = 2

    # 恢复正常
    if field.phi < field.threshold and field.integral < 5:
        field.alarm_level = 0

    return field.alarm_level

# 模拟心率变化序列：平稳→快速升高→异常高危→慢慢回落
test_heart_rate = [75,76,74,77,80,85,92,100,110,122,130,135,128,120,105,90,82,78,75]

def main():
    field = PhysicField()
    # 初始化基础安全阈值
    phy_field_init(field, 100.0)

    print("心率\t一阶速度\t二阶加速度\t积分能量\t报警等级")

    # 遍历模拟心率数据计算
    for hr in test_heart_rate:
        phy_field_update(field, hr)
        level = phy_watchdog_judge(field)

        print(f"{hr}\t{field.dot1:.2f}\t\t{field.dot2:.2f}\t\t{field.integral:.2f}\t\t{level}")

if __name__ == "__main__":
    main()
