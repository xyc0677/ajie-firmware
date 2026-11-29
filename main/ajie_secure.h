/*
 * SPDX-FileCopyrightText: 2026 ajie
 * SPDX-License-Identifier: Apache-2.0
 *
 * AJie 密码：开机密码（开机与锁屏唤醒时输入）和家长密码（儿童模式），都是 4–6 位数字。只存加盐 SHA-256
 * （16 字节随机盐，迭代 1000 次，PSA Crypto），NVS 主分区命名空间 "ajsec"。连续错 5 次锁 1 分钟，之后每错一次再锁
 * 1 分钟；错误次数存 NVS，重启不清零。恢复码：第一次设密码时生成 8 位数字，只显示一次；在密码页“忘记密码”输入
 * 恢复码会清除两个密码并关闭所有用户的儿童模式。没有恢复码只能 USB 擦除主 NVS：
 * esptool.py --chip esp32s3 erase_region 0x9000 0x5000（Wi-Fi、设置、默认用户进度一起清空）。
 *
 * AJie passcodes: a boot passcode (asked at boot and on wake from lock) and a parent passcode (kid
 * mode), both 4-6 digits. Only salted SHA-256 is stored (16-byte random salt, 1000 rounds, PSA Crypto)
 * in the main NVS namespace "ajsec". Five wrong tries lock entry for a minute, each further miss locks
 * another minute; the counter is in NVS and survives reboots. Recovery code: 8 digits generated with
 * the first passcode and shown once; entering it under "forgot" clears both passcodes and turns kid
 * mode off for every user. Without it only a USB erase of the main NVS helps:
 * esptool.py --chip esp32s3 erase_region 0x9000 0x5000 (Wi-Fi, settings and default-user progress go too).
 */
#pragma once

#include <stdbool.h>

typedef enum { AJ_PIN_BOOT = 0, AJ_PIN_PARENT, AJ_PIN_SLOTS } aj_pin_slot_t;
typedef enum { AJ_PIN_OK = 0, AJ_PIN_WRONG, AJ_PIN_LOCKED } aj_pin_result_t;

#define AJ_PIN_MIN 4
#define AJ_PIN_MAX 6
#define AJ_PIN_TRIES 5
#define AJ_PIN_LOCK_S 60
#define AJ_RECOVERY_LEN 8

bool ajie_pin_is_set(aj_pin_slot_t slot);
/// 4–6 位数字才接受。/ Accepts 4-6 digits only.
bool ajie_pin_set(aj_pin_slot_t slot, const char* pin);
void ajie_pin_clear(aj_pin_slot_t slot);
aj_pin_result_t ajie_pin_check(aj_pin_slot_t slot, const char* pin);
/// 还要等几秒（0 表示现在能输）。/ Seconds left in the lockout (0 = may try now).
int ajie_pin_lock_left_s(void);
/// 连续错了几次。/ Consecutive failures.
int ajie_pin_fails(void);
/// 生成新的恢复码写进 out（9 字节，含结尾 0），旧的作废。/ Make a new recovery code (out: 9 bytes); the old one stops working.
bool ajie_pin_new_recovery(char* out);
bool ajie_pin_has_recovery(void);
/// 恢复码正确：清除两个密码、关闭所有儿童模式。/ Correct code: clear both passcodes and all kid modes.
aj_pin_result_t ajie_pin_recover(const char* code);
