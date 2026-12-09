/********************************************************************************************************
 * @file    phy_test.c
 *
 * @brief   This is the source file for BLE SDK
 *
 * @author  BLE GROUP
 * @date    06,2022
 *
 * @par     Copyright (c) 2022, Telink Semiconductor (Shanghai) Co., Ltd.
 *          All rights reserved.
 *
 *          The information contained herein is confidential property of Telink
 *          Semiconductor (Shanghai) Co., Ltd. and is available under the terms
 *          of Commercial License Agreement between Telink Semiconductor (Shanghai)
 *          Co., Ltd. and the licensee or the terms described here-in. This heading
 *          MUST NOT be removed from this file.
 *
 *          Licensee shall not delete, modify or alter (or permit any third party to delete, modify, or
 *          alter) any information contained herein in whole or in part except as expressly authorized
 *          by Telink semiconductor (shanghai) Co., Ltd. Otherwise, licensee shall be solely responsible
 *          for any claim to the extent arising out of or relating to such deletion(s), modification(s)
 *          or alteration(s).
 *
 *          Licensees are granted free, non-transferable use of the information in this
 *          file under Mutual Non-Disclosure Agreement. NO WARRANTY of ANY KIND is provided.
 *
 *******************************************************************************************************/
#include "stack/ble/ble_common.h"
#include "tl_common.h"
#include "drivers.h"

#include "stack/ble/controller/ble_controller.h"

/**
 * @brief   PHY test mode enable or disable
 */
#if (LL_FEATURE_SUPPORT_PHY_TEST_MODE)

#define PHY_DEBUG_FLAG        0
#define PHY_CMD_SETUP         0
#define PHY_CMD_RX            1
#define PHY_CMD_TX            2
#define PHY_CMD_END           3


#define PKT_TYPE_PRBS9        0
#define PKT_TYPE_0X0F         1
#define PKT_TYPE_0X55         2
#define PKT_TYPE_0XFF         3

#define PKT_TYPE_HCI_PRBS9    0
#define PKT_TYPE_HCI_0X0F     1
#define PKT_TYPE_HCI_0X55     2
#define PKT_TYPE_HCI_PRBS15   3
#define PKT_TYPE_HCI_0XFF     4
#define PKT_TYPE_HCI_0X00     5
#define PKT_TYPE_HCI_0XF0     6
#define PKT_TYPE_HCI_0XAA     7

/**
 * @brief   PHY field of the vendor specific test commands (HCI 0xFCA1 / 0xFCA2):
 *          0x01 = 1M, 0x02 = 2M, 0x03 = coded S=8, 0x04 = coded S=2, 0x05 = private 4M, 0x06 = private 6M
 */
#define PHY_TEST_PHY_1M         0x01
#define PHY_TEST_PHY_2M         0x02
#define PHY_TEST_PHY_PRIVATE_4M 0x05
#define PHY_TEST_PHY_PRIVATE_6M 0x06

#define PHY_TEST_PRIVATE_MAX_PAYLOAD 63
/**
 * @brief   frame structure of the private 4M/6M PHY (Telink TPLL legacy packet format)
 *
 *          | preamble | access code | header | payload | CRC  |
 *          | 4B / 6B  |     4B      |   1B   |   N B   |  2B  |
 *
 *          - preamble : 4 bytes for 4M, 6 bytes for 6M (set by rf_set_pri_4M_mode()/rf_set_pri_6M_mode())
 *          - header   : 1 byte length field, 6 bits used, so payload <= 63 bytes
 *          - CRC      : CRC-16, poly 0x1021, init 0xFFFF (rf_crc_config[1])
 *          - byte time: 2 us (4M) / 4/3 us (6M)
 *          For comparison, the BLE format is: 2 bytes header + payload + 3 bytes CRC
 */
#define PHY_TEST_PRI_AC_BYTES     4
#define PHY_TEST_PRI_HEADER_BYTES 1
#define PHY_TEST_PRI_CRC_BYTES    2


#define TX_PKT_SHARE_SAVE_RAM 1

enum
{
    PHY_EVENT_STATUS     = 0,
    PHY_EVENT_PKT_REPORT = 0x8000,
};

enum
{
    PHY_STATUS_SUCCESS = 0,
    PHY_STATUS_FAIL    = 0x0001,
};

typedef struct
{
    u8  cmd;
    u8  tx_start;
    u16 pkts;

    u32 tick_tx;
    u32 interval;

} phy_data_t;

static union pkt_length_u
{
    u8 len;

    struct len_t
    {
        u8 low   : 6;
        u8 upper : 2;

    } l;
} pkt_length;

typedef struct
{
    unsigned int  len; // data max 252
    unsigned char data[254];
} uart_phy_t;

_attribute_ble_data_retention_ phy_data_t blt_phyTest;

_attribute_ble_data_retention_ unsigned char rxpara_flag = 1;

static rf_mode_e phy_test_mode = RF_MODE_BLE_1M;

/**
 * @brief   whether the RF mode is the private 4M/6M PHY
 * @note    the private PHY uses the Telink private packet format:
 *          1 byte length header + payload + 2 bytes CRC, instead of the BLE format (2 bytes header + payload + 3 bytes CRC)
 */
static inline bool blt_phyTest_isPrivatePhy(rf_mode_e rf_mode)
{
    return (rf_mode == RF_MODE_PRIVATE_4M) || (rf_mode == RF_MODE_PRIVATE_6M);
}


#if TX_PKT_SHARE_SAVE_RAM //save ramcode
_attribute_ble_data_retention_ _attribute_aligned_(4) u8 *pkt_phytest;
#else
_attribute_aligned_(4) u8 pkt_phytest[64] = {
    39,
    0,
    0,
    0,
    0,
    37,
    0,
    1,
    2,
    3,
    4,
    5,
    6,
    7};
#endif

extern void blt_hal_reset_baseband(void);

u8 phytest_rx_fifo[288];
u8 phytest_tx_fifo[288];

_attribute_ble_data_retention_ blc_phy_test_handler_t     blc_phyTest_handler   = NULL;
void blc_phy_initPhyTest_module(void)
{
    extern int blt_phyTest_main_loop(void);

    blc_ll_setPhyTestEn(1);
    blc_phyTest_handler = blt_phyTest_main_loop;
}

u8 phyTest_Channel(u8 chn)
{
    if (chn == 0) {
        return 37;
    } else if (chn < 12) {
        return chn - 1;
    } else if (chn == 12) {
        return 38;
    } else if (chn < 39) {
        return chn - 2;
    } else {
        return 39;
    }
}

void phyTest_PRBS9(u8 *p, int n)
{
    //PRBS9: (x >> 1) | (((x<<4) ^ (x<<8)) & 0x100)
    u16 x = 0x1ff;
    for (int i = 0; i < n; i++) {
        u8 d = 0;
        for (int j = 0; j < 8; j++) {
            if (x & 1) {
                d |= BIT(j);
            }
            x = (x >> 1) | (((x << 4) ^ (x << 8)) & 0x100);
        }
        *p++ = d;
    }
}

void phyTest_PRBS15(u8 *p, int n)
{
    u16 x = 0x7fff;
    for (int i = 0; i < n; i++) {
        u8 d = 0;
        for (int j = 0; j < 8; j++) {
            if (x & 1) {
                d |= BIT(j);
            }
            x = (x >> 1) | (((x << 13) ^ (x << 14)) & 0x4000);
        }
        *p++ = d;
    }
}

unsigned int blt_getPktInterval(unsigned char payload_len, rf_mode_e mode)
{
    unsigned int  total_len, byte_time = 8;
    unsigned char preamble_len;
    unsigned int  total_time;

    if (mode == RF_MODE_BLE_1M)                                                          //1m
    {
        preamble_len = reg_rf_preamble_trail & 0x1f;
        total_len    = preamble_len + 4 + 2 + payload_len + 3;                           // preamble + access_code + header + payload + crc
        byte_time    = 8;
        return (((byte_time * total_len + 249 + 624) / 625) * 625);
    } else if (mode == RF_MODE_BLE_2M)                                                   //2m
    {
        preamble_len = reg_rf_preamble_trail & 0x1f;
        total_len    = preamble_len + 4 + 2 + payload_len + 3;                           // preamble + access_code + header + payload + crc
        byte_time    = 4;
        return (((byte_time * total_len + 249 + 624) / 625) * 625);
    } else if (mode == RF_MODE_LR_S2_500K)                                               // s=2
    {
        byte_time  = 2;                                                                  //2us/bit
        total_time = (80 + 256 + 16 + 24) + (16 + payload_len * 8 + 24 + 3) * byte_time; // preamble + access_code + coding indicator + TERM1 + header + payload + crc + TERM2
        return (((total_time + 249 + 624) / 625) * 625);
    } else if (mode == RF_MODE_LR_S8_125K)                                               //s=8
    {
        byte_time  = 8;                                                                  //8us/bit
        total_time = (80 + 256 + 16 + 24) + (16 + payload_len * 8 + 24 + 3) * byte_time; // preamble + access_code + coding indicator + TERM1 + header + payload + crc + TERM2
        return (((total_time + 249 + 624) / 625) * 625);
    }

    else if (mode == RF_MODE_PRIVATE_4M)                                                 // private 4M
    {
        preamble_len = reg_rf_preamble_trail & 0x1f;
        total_len    = preamble_len + 4 + 1 + payload_len + 2;                           // preamble + access_code + header + payload + crc
        byte_time    = 2;                                                                //2us/byte
        return (((byte_time * total_len + 249 + 624) / 625) * 625);
    } else if (mode == RF_MODE_PRIVATE_6M)                                               // private 6M
    {
        preamble_len = reg_rf_preamble_trail & 0x1f;
        total_len    = preamble_len + 4 + 1 + payload_len + 2;                           // preamble + access_code + header + payload + crc
        total_time   = (total_len * 4 + 2) / 3;                                          //1.33us/byte
        return (((total_time + 249 + 624) / 625) * 625);
    }

    return 0;
}

/**
 * @brief   pure air time (us) of one test packet, without the 625 us slot rounding of blt_getPktInterval()
 * @param[in]   payload_len - payload length in bytes
 * @param[in]   mode        - RF mode, the preamble length is read from the register of the current mode
 * @return  air time in us, 0 if the mode is not supported
 * @note    blt_phyTest.interval (used by blt_phyTest_main_loop) is this air time rounded up to the next 625 us slot;
 *          call this function after blt_InitPhyTestDriver() so the preamble length register matches "mode"
 */
unsigned int blt_phyTest_getAirTimeUs(unsigned char payload_len, rf_mode_e mode)
{
    unsigned int preamble_len = reg_rf_preamble_trail & 0x1f;
    unsigned int total_len;

    if (mode == RF_MODE_BLE_1M) {
        total_len = preamble_len + 4 + 2 + payload_len + 3; // preamble + access_code + header + payload + crc
        return total_len * 8;
    } else if (mode == RF_MODE_BLE_2M) {
        total_len = preamble_len + 4 + 2 + payload_len + 3;
        return total_len * 4;
    } else if (mode == RF_MODE_LR_S2_500K) {
        return (80 + 256 + 16 + 24) + (16 + payload_len * 8 + 24 + 3) * 2;
    } else if (mode == RF_MODE_LR_S8_125K) {
        return (80 + 256 + 16 + 24) + (16 + payload_len * 8 + 24 + 3) * 8;
    }

    else if (mode == RF_MODE_PRIVATE_4M) {
        total_len = preamble_len + PHY_TEST_PRI_AC_BYTES + PHY_TEST_PRI_HEADER_BYTES + payload_len + PHY_TEST_PRI_CRC_BYTES;
        return total_len * 2; //2us/byte
    } else if (mode == RF_MODE_PRIVATE_6M) {
        total_len = preamble_len + PHY_TEST_PRI_AC_BYTES + PHY_TEST_PRI_HEADER_BYTES + payload_len + PHY_TEST_PRI_CRC_BYTES;
        return (total_len * 4 + 2) / 3; //1.33us/byte
    }

    return 0;
}

static void set_rf_rxCalibrationFunction(u8 en, u8 rx_chn)
{
    (void)en; //unused, remove warning
#if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92)  || (MCU_CORE_TYPE == MCU_CORE_TL521X) || \
    (MCU_CORE_TYPE == MCU_CORE_TL322X))
    delay_us(30);
    unsigned char freq = phyTest_Channel(rx_chn);
    if (rxpara_flag == 1) {
        rf_set_rxpara();
        rxpara_flag = 0;
    }

    if (freq == 10 || freq == 21 || freq == 33) {
        rf_ldot_ldo_rxtxlf_bypass_en();
    } else {
        rf_ldot_ldo_rxtxlf_bypass_dis();
    }
#else
    (void)rx_chn; //unused, remove warning
#endif
}

ble_sts_t blt_phyTest_hci_setReceiverTest_V1(hci_le_receiverTestV1_cmdParam_t *param)
{
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }

    blt_phyTest.pkts = 0;
    rf_set_tx_rx_off();
    rf_set_tx_rx_off_auto_mode();
    u8 rx_chn = param->rxChn; //frequency
    rf_set_ble_chn(phyTest_Channel(rx_chn));
    reg_rf_ll_rx_fst_timeout = 0x0fffffff;
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_RX_ON);
    }
    // rf_start_fsm(FSM_SRX, NULL, reg_system_tick + 50);
    rf_start_srx(reg_system_tick);
    delay_us(30);
    set_rf_rxCalibrationFunction(1, rx_chn);
    rf_set_rx_settle_time(85);
    rf_set_rx_maxlen(0xff); //max length is 255
    blt_phyTest.cmd = PHY_CMD_RX;
    return BLE_SUCCESS;
}

ble_sts_t blt_phyTest_2wireUart_setTransmitterTest_V1(u8 tx_chn, u8 length, u8 pkt_type, rf_mode_e mod)
{
    unsigned int transLen;
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }


    if (pkt_type == PKT_TYPE_PRBS9) {
        pkt_phytest[4] = 0;
        phyTest_PRBS9(pkt_phytest + 6, length);
    } else if (pkt_type == PKT_TYPE_0X0F) {
        pkt_phytest[4] = 1;
        memset(pkt_phytest + 6, 0x0f, length);
    } else if (pkt_type == PKT_TYPE_0X55) {
        pkt_phytest[4] = 2;
        memset(pkt_phytest + 6, 0x55, length);
    } else if (pkt_type == PKT_TYPE_0XFF) {
        if (mod == RF_MODE_LR_S2_500K || mod == RF_MODE_LR_S8_125K) {
            pkt_phytest[4] = 4;
            memset(pkt_phytest + 6, 0xff, length);
        }
    }
    transLen       = length + 2;
    transLen       = rf_tx_packet_dma_len(transLen);
    pkt_phytest[3] = (transLen >> 24) & 0xff;
    pkt_phytest[2] = (transLen >> 16) & 0xff;
    pkt_phytest[1] = (transLen >> 8) & 0xff;
    pkt_phytest[0] = transLen & 0xff;
    pkt_phytest[5] = length;
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_TX_ON);
    }
    rf_set_ble_chn(phyTest_Channel(tx_chn));
    rf_set_tx_rx_off_auto_mode();
    rf_clr_tx_rptr(0);
    blt_phyTest.interval = blt_getPktInterval(length, mod);
/* DMA reset & reset baseband, special situation, debug ongoing, SiHui and QiuWei will process later */
#if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92))
    dma_chn_dis(DMA0); /* reset RF TX DMA channels */
#endif
    rf_set_tx_dma(0, 288);

    blt_phyTest.pkts     = 0;
    blt_phyTest.tx_start = 1;
    blt_phyTest.cmd      = PHY_CMD_TX;

    return BLE_SUCCESS;
}

ble_sts_t blt_phyTest_hci_setTransmitterTest_V1(hci_le_transmitterTestV1_cmdParam_t *param)
{
    unsigned int transLen;
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }
    u8 pkt_type = param->pktPayload;
    if (pkt_type == PKT_TYPE_HCI_PRBS9) {
        pkt_phytest[4] = 0;
        phyTest_PRBS9(pkt_phytest + 6, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_0X0F) {
        pkt_phytest[4] = 1;
        memset(pkt_phytest + 6, 0x0f, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_0X55) {
        pkt_phytest[4] = 2;
        memset(pkt_phytest + 6, 0x55, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_PRBS15) {
        pkt_phytest[4] = 3;
        phyTest_PRBS15(pkt_phytest + 6, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_0XFF) {
        pkt_phytest[4] = 4;
        memset(pkt_phytest + 6, 0xff, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_0X00) {
        pkt_phytest[4] = 5;
        memset(pkt_phytest + 6, 0x00, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_0XF0) {
        pkt_phytest[4] = 6;
        memset(pkt_phytest + 6, 0xf0, param->testDataLen);
    } else if (pkt_type == PKT_TYPE_HCI_0XAA) {
        pkt_phytest[4] = 7;
        memset(pkt_phytest + 6, 0xaa, param->testDataLen);
    }
    transLen       = param->testDataLen + 2;
    transLen       = rf_tx_packet_dma_len(transLen);
    pkt_phytest[3] = (transLen >> 24) & 0xff;
    pkt_phytest[2] = (transLen >> 16) & 0xff;
    pkt_phytest[1] = (transLen >> 8) & 0xff;
    pkt_phytest[0] = transLen & 0xff;
    pkt_phytest[5] = param->testDataLen;
    pkt_length.len = param->testDataLen;
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_TX_ON);
    }
    rf_set_ble_chn(phyTest_Channel(param->txChn));
    rf_clr_tx_rptr(0);
/* DMA reset & reset baseband, special situation, debug ongoing, SiHui and QiuWei will process later */
#if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92))
    dma_chn_dis(DMA0); /* reset RF TX DMA channels */
#endif
    rf_set_tx_dma(0, 288);
    blt_phyTest.interval = blt_getPktInterval(param->testDataLen, RF_MODE_BLE_1M);
    blt_phyTest.pkts     = 0;
    blt_phyTest.tx_start = 1;
    blt_phyTest.cmd      = PHY_CMD_TX;
    return BLE_SUCCESS;
}

ble_sts_t blt_phyTest_hci_setReceiverTest_V2(hci_le_receiverTestV2_cmdParam_t *param)
{
    u8 rx_chn           = param->rxChn;
    u8 phy_mode         = param->phys;
    u8 modulation_index = param->modulationIndex;
    rf_mode_init();
    rf_modem_hp_path(1);
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }

    my_dump_str_data(PHY_DEBUG_FLAG, "phy_test rx v2", 0, 0);

    blt_phyTest.pkts = 0;
    rf_set_ble_chn(phyTest_Channel(rx_chn));
    if (phy_mode == 0x01) {
        blt_InitPhyTestDriver(RF_MODE_BLE_1M);
    } else if (phy_mode == 0x02) {
        blt_InitPhyTestDriver(RF_MODE_BLE_2M);
    } else if (phy_mode == 0x03) {
        blt_InitPhyTestDriver(RF_MODE_LR_S8_125K);
    } else if (phy_mode == 0x04) //s=2
    {
        blt_InitPhyTestDriver(RF_MODE_LR_S2_500K);
    }
    if (modulation_index == 0x00) {
    } else if (modulation_index == 0x01) {
    }
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_RX_ON);
    }
    rf_set_tx_rx_off();
    rf_set_tx_rx_off_auto_mode();
    rf_set_ble_chn(phyTest_Channel(rx_chn));
    reg_rf_ll_rx_fst_timeout = 0x0fffffff;
    // rf_start_fsm(FSM_SRX, NULL, reg_system_tick + 50);
    rf_start_srx(reg_system_tick);
    set_rf_rxCalibrationFunction(1, rx_chn);
    rf_set_rx_settle_time(85);
    rf_set_rx_maxlen(0xff); //max length is 255
    blt_phyTest.cmd = PHY_CMD_RX;
    return BLE_SUCCESS;
}

/**
 * @brief   HCI RF_Channel (0x00~0x4F) to frequency in MHz, Direct Test Mode: 2402 + N
 */
static u16 blt_phyTest_hciChnToFreqMHz(u8 hci_chn)
{
    return 2400 + hci_chn;
}

static u32 hs_valid_chn_table[3] = {
    0x000007FF,   /* bits 0-31:  channels 0-10 valid */
    0x1FFFFFFC,   /* bits 32-63: channels 34-60 valid (bits 2-28) */
    0x00000000,   /* bits 64-95: channels 64-80 none valid */
};

inline u8 hs_chn_in_rxtxlf_table(u8 chn){
    return (chn <= 80) ? ((hs_valid_chn_table[chn >> 5] >> (chn & 0x1F)) & 1) : 0;
}

/* valid_chn_table: bitmask for valid channels (0-80), each bit represents one channel */
static u32 normal_valid_chn_table[3] = {
    0x03800003,   /* bits 0-31:  channels 0, 1, 23, 24, 25 valid */
    0x00038000,   /* bits 32-63: channels 47, 48, 49 valid (bits 15, 16, 17) */
    0x00000380,   /* bits 64-95: channels 71, 72, 73 valid (bits 7, 8, 9) */
};


inline u8 normal_chn_in_rxtxlf_table(u8 chn){
    return (chn <= 80) ? ((normal_valid_chn_table[chn >> 5] >> (chn & 0x1F)) & 1) : 0;
}

/**
 * @brief   RX test on the private 4M/6M PHY: same flow as the V2 RX test
 * @param[in]   freq_mhz - RF frequency in MHz, 2400~2480
 * @param[in]   rf_mode  - RF_MODE_PRIVATE_4M / RF_MODE_PRIVATE_6M
 * @return  BLE_SUCCESS / HCI_ERR_INVALID_HCI_CMD_PARAMS
 * @note    the private PHY uses the Telink private packet format:
 *          1 byte length header + payload + 2 bytes CRC, instead of the BLE format (2 bytes header + payload + 3 bytes CRC)
 */
ble_sts_t blt_phyTest_setPrivateReceiverTest(u16 freq_mhz, rf_mode_e rf_mode)
{
    if (freq_mhz < 2400 || freq_mhz > 2480) {
        return HCI_ERR_INVALID_HCI_CMD_PARAMS;
    }
    rf_mode_init();
    rf_modem_hp_path(1);
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }

    my_dump_str_data(PHY_DEBUG_FLAG, "phy_test rx private", 0, 0);

    blt_phyTest.pkts = 0;
    blt_InitPhyTestDriver(rf_mode);
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_RX_ON);
    }
    rf_set_tx_rx_off();
    rf_set_tx_rx_off_auto_mode();
    rf_set_chn((signed char)(freq_mhz - 2400));
    reg_rf_ll_rx_fst_timeout = 0x0fffffff;
    // rf_start_fsm(FSM_SRX, NULL, reg_system_tick + 50);
    rf_start_srx(reg_system_tick);
    /* same RX calibration as set_rf_rxCalibrationFunction(), the LDO rxtxlf bypass bands are given in MHz here */
    delay_us(30);
    if (rxpara_flag == 1) {
        rf_set_rxpara();
        rxpara_flag = 0;
    }
    if (hs_chn_in_rxtxlf_table((freq_mhz - 2400))) {
        rf_ldot_ldo_rxtxlf_bypass_en();
    } else {
        rf_ldot_ldo_rxtxlf_bypass_dis();
    }
    rf_set_rx_settle_time(85);
    rf_set_rx_maxlen(0xff); //max length is 255
    blt_phyTest.cmd = PHY_CMD_RX;
    return BLE_SUCCESS;
}

/**
 * @brief   vendor specific HCI 0xFCA2 "LE Receiver Test v3": same parameters as the standard command (OCF 0x004F),
 *          but the PHY field also selects 0x05 = private 4M / 0x06 = private 6M (coded S=8 / S=2 are not supported)
 */
ble_sts_t blt_phyTest_hci_setVendorReceiverTest_V3(hci_le_receiverTestV3_cmdParam_t *param)
{
    rf_mode_e rf_mode;

    if(param->phy == PHY_TEST_PHY_PRIVATE_4M) rf_mode = RF_MODE_PRIVATE_4M;
    else if(param->phy == PHY_TEST_PHY_PRIVATE_6M) rf_mode = RF_MODE_PRIVATE_6M;
    else return HCI_ERR_INVALID_HCI_CMD_PARAMS;

    return blt_phyTest_setPrivateReceiverTest(blt_phyTest_hciChnToFreqMHz(param->rxChn), rf_mode);
}

ble_sts_t blt_phyTest_hci_setTransmitterTest_V2(hci_le_transmitterTestV2_cmdParam_t *param)
{
    unsigned int transLen;
    u8           tx_chn   = param->txChn;
    u8           length   = param->testDataLen;
    u8           pkt_type = param->pktPayload;
    u8           phy_mode = param->phy;
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }

    my_dump_str_data(PHY_DEBUG_FLAG, "phy_test tx v2", 0, 0);
    rf_mode_init();
    rf_modem_hp_path(1);
    if (phy_mode == 0x01) {
        blt_InitPhyTestDriver(RF_MODE_BLE_1M);
        blt_phyTest.interval = blt_getPktInterval(length, RF_MODE_BLE_1M);
    } else if (phy_mode == 0x02) {
        blt_InitPhyTestDriver(RF_MODE_BLE_2M);
        blt_phyTest.interval = blt_getPktInterval(length, RF_MODE_BLE_2M);
    } else if (phy_mode == 0x03) {
        blt_InitPhyTestDriver(RF_MODE_LR_S8_125K);
        blt_phyTest.interval = blt_getPktInterval(length, RF_MODE_LR_S8_125K);
    } else if (phy_mode == 0x04) {
        blt_InitPhyTestDriver(RF_MODE_LR_S2_500K);
        blt_phyTest.interval = blt_getPktInterval(length, RF_MODE_LR_S2_500K);
    }
    if (pkt_type == PKT_TYPE_HCI_PRBS9) {
        pkt_phytest[4] = 0;
        phyTest_PRBS9(pkt_phytest + 6, length);
    } else if (pkt_type == PKT_TYPE_HCI_0X0F) {
        pkt_phytest[4] = 1;
        memset(pkt_phytest + 6, 0x0f, length);
    } else if (pkt_type == PKT_TYPE_HCI_0X55) {
        pkt_phytest[4] = 2;
        memset(pkt_phytest + 6, 0x55, length);
    } else if (pkt_type == PKT_TYPE_HCI_PRBS15) {
        pkt_phytest[4] = 3;
        phyTest_PRBS15(pkt_phytest + 6, length);
    } else if (pkt_type == PKT_TYPE_HCI_0XFF) {
        pkt_phytest[4] = 4;
        memset(pkt_phytest + 6, 0xff, length);
    } else if (pkt_type == PKT_TYPE_HCI_0X00) {
        pkt_phytest[4] = 5;
        memset(pkt_phytest + 6, 0x00, length);
    } else if (pkt_type == PKT_TYPE_HCI_0XF0) {
        pkt_phytest[4] = 6;
        memset(pkt_phytest + 6, 0xf0, length);
    } else if (pkt_type == PKT_TYPE_HCI_0XAA) {
        pkt_phytest[4] = 7;
        memset(pkt_phytest + 6, 0xaa, length);
    }
    transLen       = length + 2;
    transLen       = rf_tx_packet_dma_len(transLen);
    pkt_phytest[3] = (transLen >> 24) & 0xff;
    pkt_phytest[2] = (transLen >> 16) & 0xff;
    pkt_phytest[1] = (transLen >> 8) & 0xff;
    pkt_phytest[0] = transLen & 0xff;
    pkt_phytest[5] = length;
    pkt_length.len = length;
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_TX_ON);
    }
    rf_set_ble_chn(phyTest_Channel(tx_chn));
    rf_clr_tx_rptr(0);

/* DMA reset & reset baseband, special situation, debug ongoing, SiHui and QiuWei will process later */
#if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92))
    dma_chn_dis(DMA0); /* reset RF TX DMA channels */
#endif
    rf_set_tx_dma(0, 288);
    blt_phyTest.pkts     = 0;
    blt_phyTest.tx_start = 1;
    blt_phyTest.cmd      = PHY_CMD_TX;
    return BLE_SUCCESS;
}

/**
 * @brief   TX test on the private 4M/6M PHY: same flow as the V2 TX test, except for the packet format
 * @param[in]   freq_mhz - RF frequency in MHz, 2400~2480
 * @param[in]   length   - payload length, <= 63
 * @param[in]   pkt_type - HCI Packet_Payload
 * @param[in]   rf_mode  - RF_MODE_PRIVATE_4M / RF_MODE_PRIVATE_6M
 * @return  BLE_SUCCESS / HCI_ERR_INVALID_HCI_CMD_PARAMS
 * @note    private packet: [4] length header, [5..] payload, 2 bytes CRC
 *          (BLE packet: [4] header 0, [5] header 1, [6..] payload, 3 bytes CRC)
 *          the length header only has 6 bits: TPLL_MAX_LEGACY_VARIABLE_PAYLOAD_LENGTH = 63
 */
ble_sts_t blt_phyTest_setPrivateTransmitterTest(u16 freq_mhz, u8 length, u8 pkt_type, rf_mode_e rf_mode)
{
    unsigned int transLen;
    if (freq_mhz < 2400 || freq_mhz > 2480 || length > PHY_TEST_PRIVATE_MAX_PAYLOAD) {
        return HCI_ERR_INVALID_HCI_CMD_PARAMS;
    }
    if (!blc_ll_getPhyTestStart()) { //must set phy mode
        blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
    }

    my_dump_str_data(PHY_DEBUG_FLAG, "phy_test tx private", 0, 0);
    rf_mode_init();
    rf_modem_hp_path(1);
    blt_InitPhyTestDriver(rf_mode);
    blt_phyTest.interval = blt_getPktInterval(length, rf_mode);

    pkt_phytest[4] = length;
    if (pkt_type == PKT_TYPE_HCI_PRBS9) {
        phyTest_PRBS9(pkt_phytest + 5, length);
    } else if (pkt_type == PKT_TYPE_HCI_0X0F) {
        memset(pkt_phytest + 5, 0x0f, length);
    } else if (pkt_type == PKT_TYPE_HCI_0X55) {
        memset(pkt_phytest + 5, 0x55, length);
    } else if (pkt_type == PKT_TYPE_HCI_PRBS15) {
        phyTest_PRBS15(pkt_phytest + 5, length);
    } else if (pkt_type == PKT_TYPE_HCI_0XFF) {
        memset(pkt_phytest + 5, 0xff, length);
    } else if (pkt_type == PKT_TYPE_HCI_0X00) {
        memset(pkt_phytest + 5, 0x00, length);
    } else if (pkt_type == PKT_TYPE_HCI_0XF0) {
        memset(pkt_phytest + 5, 0xf0, length);
    } else if (pkt_type == PKT_TYPE_HCI_0XAA) {
        memset(pkt_phytest + 5, 0xaa, length);
    }
    transLen       = rf_tx_packet_dma_len(length + 1);
    pkt_phytest[3] = (transLen >> 24) & 0xff;
    pkt_phytest[2] = (transLen >> 16) & 0xff;
    pkt_phytest[1] = (transLen >> 8) & 0xff;
    pkt_phytest[0] = transLen & 0xff;
    pkt_length.len = length;
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_TX_ON);
    }
    rf_set_chn((signed char)(freq_mhz - 2400)); //rf_set_chn() sets 2400 + chn MHz
    rf_clr_tx_rptr(0);
    rf_set_tx_dma(0, 288);
    blt_phyTest.pkts     = 0;
    blt_phyTest.tx_start = 1;
    blt_phyTest.cmd      = PHY_CMD_TX;
    return BLE_SUCCESS;
}

/**
 * @brief   vendor specific HCI 0xFCA1 "LE Transmitter Test v4": same parameters as the standard command (OCF 0x007B),
 *          but the PHY field also selects 0x05 = private 4M / 0x06 = private 6M (coded S=8 / S=2 are not supported)
 * @param[in]   cmd_len - parameter length of the HCI command, locates TX_Power_Level
 * @return  BLE_SUCCESS / HCI_ERR_UNSUPPORTED_FEATURE_PARAM_VALUE / HCI_ERR_INVALID_HCI_CMD_PARAMS
 * @note    CTE parameters are ignored
 */
ble_sts_t blt_phyTest_hci_setVendorTransmitterTest_V4(hci_le_transmitterTestV4_cmdParam_t *param, u8 cmd_len)
{
    rf_mode_e rf_mode;
    ble_sts_t sts = BLE_SUCCESS;

    if(param->phy == PHY_TEST_PHY_PRIVATE_4M) rf_mode = RF_MODE_PRIVATE_4M;
    else if(param->phy == PHY_TEST_PHY_PRIVATE_6M) rf_mode = RF_MODE_PRIVATE_6M;
    else return HCI_ERR_INVALID_HCI_CMD_PARAMS;

    return blt_phyTest_setPrivateTransmitterTest(blt_phyTest_hciChnToFreqMHz(param->txChn), param->testDataLen, param->pktPayload, rf_mode);
}

ble_sts_t blt_phyTest_hci_setTransmitterTest_V4(hci_le_transmitterTestV4_cmdParam_t *param)
{
    //CTE_Length,
    //CTE_Type,
    //Switching_Pattern_Length,
    //Antenna_IDs[i]

    //power
    s8 TX_Power_Level = param->antennaId[param->CTELen];
    if (TX_Power_Level > 20 || TX_Power_Level < -127) {
        return HCI_ERR_UNSUPPORTED_FEATURE_PARAM_VALUE;
    }
    rf_power_level_index_e index = rf_ble_get_tx_pwr_idx(TX_Power_Level);
    rf_set_power_level_index(index);
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_TX_ON);
    }
    return blt_phyTest_hci_setTransmitterTest_V2((hci_le_transmitterTestV2_cmdParam_t *)param);
}



ble_sts_t blt_phyTest_setTestEnd(u8 *pkt_num)
{
    //Num Packets
#if LL_FEATURE_SUPPORT_HIGHER_DATA_THROUGHPUT
    #define PHY_TEST_CMD_HDT_TX        4
    #define PHY_TEST_CMD_HDT_RX        5


    if (blt_phyTest.cmd == PHY_TEST_CMD_HDT_RX) {

        if (!blc_ll_getPhyTestStart()) { //must set phy mode
            //blc_phy_setHdtPhyTestEnable(BLC_PHYTEST_ENABLE);
        }

        HDT_HCI_LOG("hdt phy_test end,pkts or blocks = %x", blt_phyTest.pkts);

        pkt_num[0] = U16_LO(blt_phyTest.pkts);
        pkt_num[1] = U16_HI(blt_phyTest.pkts);


        //HDT RF stop machine
        //DMA reset
        //clear all RFIRQ status
        //rf_ldot_ldo_rxtxlf_bypass_dis()

        if (blc_rf_pa_cb) {
          blc_rf_pa_cb(PA_TYPE_OFF);
        }

    }else{
#endif
        if (!blc_ll_getPhyTestStart()) { //must set phy mode
            blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
        }

        // HDT_HCI_LOG("phy_test end,pkts = %x", blt_phyTest.pkts);

        if (blt_phyTest.cmd == PHY_CMD_RX) {
            pkt_num[0] = U16_LO(blt_phyTest.pkts);
            pkt_num[1] = U16_HI(blt_phyTest.pkts);
        } else {
            //The Num_Packets for a transmitter test shall be reported as 0x0000.
            pkt_num[0] = 0;
            pkt_num[1] = 0;
        }


        rf_set_tx_rx_off();
        rf_set_tx_rx_off_auto_mode(); //    STOP_RF_STATE_MACHINE;
        reg_rf_ll_cmd = 0x80;;

        /* DMA reset & reset baseband, special situation, debug ongoing, SiHui and QiuWei will process later */
    #if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92))
        dma_chn_dis(DMA0); /* reset RF TX DMA channels */
    #endif
        delay_us(30);
        CLEAR_ALL_RFIRQ_STATUS;
    #if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92) || (MCU_CORE_TYPE == MCU_CORE_TL521X))
        rf_ldot_ldo_rxtxlf_bypass_dis();
    #endif
        if (blc_rf_pa_cb) {
            blc_rf_pa_cb(PA_TYPE_OFF);
        }
#if LL_FEATURE_SUPPORT_HIGHER_DATA_THROUGHPUT
    }
    #undef PHY_TEST_CMD_HDT_TX
    #undef PHY_TEST_CMD_HDT_RX
#endif

   blt_hal_reset_baseband();

    blt_phyTest.pkts       = 0; //clear
    blc_ll_setPhyTestStart(0);
    blt_phyTest.cmd        = PHY_CMD_END;
    return BLE_SUCCESS;
}

ble_sts_t blt_phyTest_setReset(void)
{
    reg_rf_ll_cmd = 0x80;;

/* DMA reset & reset baseband, special situation, debug ongoing, SiHui and QiuWei will process later */
#if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92))
    dma_chn_dis(DMA0); /* reset RF TX DMA channels */
#endif

    rf_set_tx_rx_off();
    if (blc_rf_pa_cb) {
        blc_rf_pa_cb(PA_TYPE_OFF);
    }
#if ((MCU_CORE_TYPE == MCU_CORE_B91) || (MCU_CORE_TYPE == MCU_CORE_B92) || (MCU_CORE_TYPE == MCU_CORE_TL521X))
    rf_ldot_ldo_rxtxlf_bypass_dis();
#endif
    CLEAR_ALL_RFIRQ_STATUS;
    blt_phyTest.pkts = 0;

    return BLE_SUCCESS;
}

ble_sts_t blc_phy_setPhyTestEnable(u8 en)
{
    u32 r = irq_disable();


    if (en && !blc_ll_getPhyTestStart()) {
        DBG_CHN0_HIGH;
        clic_interrupt_disable(IRQ_SYSTIMER);
        stimer_clr_irq_status_n22();
        rf_clr_irq_mask(0XFFFF);
        CLEAR_ALL_RFIRQ_STATUS;

        blt_hal_reset_baseband();

        blc_ll_resetBlmsState();
        
        blc_ll_setPhyTestStart(en); //It must be placed before blt_InitPhyTestDriver

        rf_mode_init();
        rf_modem_hp_path(1);
        blt_InitPhyTestDriver(RF_MODE_BLE_1M);
        rf_access_code_comm(0x29417671);
        rf_set_ble_crc_value(0x555555);
        ble_rf_set_rx_dma(phytest_rx_fifo, 255);
        reg_rf_ll_rx_fst_timeout = 1000000; //EBQ delay send rx ,  65536



#if TX_PKT_SHARE_SAVE_RAM
        //todo why not use blt_txfifo
        pkt_phytest         = phytest_tx_fifo;
        *(u32 *)pkt_phytest = 39;
        pkt_phytest[4]      = 0;
        pkt_phytest[5]      = 37;
#endif

        my_dump_str_data(PHY_DEBUG_FLAG, "phytest_start", 0, 0);
    }

    else if (!en && blc_ll_getPhyTestStart()) {
        start_reboot(); //clear all status
        my_dump_str_data(PHY_DEBUG_FLAG, "phytest_dis", 0, 0);
    }


     blc_ll_setPhyTestStart(en);
    my_dump_str_data(PHY_DEBUG_FLAG, "phytest_init", 0, 0);

    irq_restore(r);

    return BLE_SUCCESS;
}

bool blc_phy_isPhyTestEnable(void)
{
    return blc_ll_getPhyTestStart();
}

int blc_phytest_cmd_handler(u8 *p, int n)
{
    (void)n; //unused, remove warning

    //Commands and Events are sent most significant byte (MSB) first, followed
    //by the least significant byte (LSB).
    blt_phyTest.cmd = p[0] >> 6;
    u16 phy_event   = 0;


    if (blt_phyTest.cmd == PHY_CMD_SETUP) //reset
    {
        u8 ctrl = p[0] & 0x3f;


        if (ctrl == 0) {
            u8 para = (p[1] >> 2) & 0x3f;
            if (para == 0) {
                pkt_length.l.upper = 0;
                phy_event          = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_FAIL;
            }
            blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
        } else if (ctrl == 1) {
            u8 para = (p[1] >> 2) & 0x3f;
            if (para <= 3) {
                pkt_length.l.upper = para & 0x03;
                phy_event          = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_FAIL;
            }
            blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
        } else if (ctrl == 2) {
            u8 para = (p[1] >> 2) & 0x3f;
            blc_phy_setPhyTestEnable(BLC_PHYTEST_ENABLE);
            if (para == 1) //BLE 1M
            {
                blt_InitPhyTestDriver(RF_MODE_BLE_1M);
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else if (para == 2) //BLE 2M
            {
                blt_InitPhyTestDriver(RF_MODE_BLE_2M);
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else if (para == 3) //s=8
            {
                blt_InitPhyTestDriver(RF_MODE_LR_S8_125K);
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else if (para == 4) //s=2
            {
                blt_InitPhyTestDriver(RF_MODE_LR_S2_500K);
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_FAIL;
            }
        } else if (ctrl == 3) {
            u8 para = (p[1] >> 2) & 0x3f;
            (void)para; //unused, remove warning
            //TODO standard modulation / stable modulation
            phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
        } else if (ctrl == 4) {
            u8 para = (p[1] >> 2) & 0x3f;
            (void)para; //unused, remove warning
            phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS | BIT(1) | BIT(2);
        } else if (ctrl == 5) {
            u8 para = (p[1] >> 2) & 0x3f;
            if (para == 0) {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS | (251 << 1);
            } else if (para == 1) {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS | (17040 << 1);
            } else if (para == 2) {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS | (251 << 1);
            } else if (para == 3) {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS | (17040 << 1);
            } else {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_FAIL;
            }
        } else if (ctrl == 9) {
            s8 para = (s8)p[1];
            if (para <= 20 && para >= -127) {
                rf_power_level_index_e index = rf_ble_get_tx_pwr_idx(para);
                rf_set_power_level_index(index);
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
            } else {
                phy_event = PHY_EVENT_STATUS | PHY_STATUS_FAIL;
            }
        }
        blt_phyTest_setReset();
    } else if (blt_phyTest.cmd == PHY_CMD_RX) //rx
    {
        u8 chn           = p[0] & 0x3f;
        pkt_length.l.low = (p[1] >> 2) & 0x3f;

        blt_phyTest_hci_setReceiverTest_V1((hci_le_receiverTestV1_cmdParam_t *)&chn);
        phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
    } else if (blt_phyTest.cmd == PHY_CMD_TX) //tx
    {
        u8 chn           = p[0] & 0x3f;
        u8 pkt_type      = p[1] & 0x03;
        pkt_length.l.low = (p[1] >> 2) & 0x3f;

        blt_phyTest_2wireUart_setTransmitterTest_V1(chn, pkt_length.len, pkt_type, phy_test_mode);
        phy_event = PHY_EVENT_STATUS | PHY_STATUS_SUCCESS;
    } else if (blt_phyTest.cmd == PHY_CMD_END) //end
    {
        u16 pkt_num;
        phy_event = PHY_EVENT_PKT_REPORT | blt_phyTest.pkts;
        blt_phyTest_setTestEnd((u8 *)&pkt_num);
    }

    u8 returnPara[2] = {phy_event >> 8, phy_event};
    blc_hci_send_event(HCI_FLAG_EVENT_PHYTEST_2_WIRE_UART, returnPara, 2);


    return 0;
}

_attribute_ble_ram_code_noinline_ void blt_hdtPhyTest_main_loop(void)
{
    #define PHY_CMD_HDT_TX        4
    #define PHY_CMD_HDT_RX        5
    #define PHY_CMD_END_V2        6

    if(blt_phyTest.cmd == PHY_CMD_HDT_TX) {
        if (clock_time_exceed(blt_phyTest.tick_tx, blt_phyTest.interval) || blt_phyTest.tx_start) //pkt_interval
        {
            if (blt_phyTest.tx_start) {
                blt_phyTest.tx_start = 0;
            }
            //hdt rf machine
        }
    } else if (blt_phyTest.cmd == PHY_CMD_HDT_RX) {

    }else if (blt_phyTest.cmd == PHY_CMD_END_V2) {

    }
    #undef PHY_CMD_HDT_TX
    #undef PHY_CMD_HDT_RX
    #undef PHY_CMD_END_V2
}

_attribute_ble_ram_code_noinline_ int blt_phyTest_main_loop(void)
{
    //phytest depend on blc_hci_rx_handler/blc_hci_tx_handler, so it must before phytest

    if (blt_phyTest.cmd == PHY_CMD_TX) {
        if (clock_time_exceed(blt_phyTest.tick_tx, blt_phyTest.interval) || blt_phyTest.tx_start) //pkt_interval
        {
            reg_rf_ll_cmd = 0x80;                                                                // stop SM
            CLEAR_ALL_RFIRQ_STATUS;
            if (blt_phyTest.tx_start) {
                blt_phyTest.tx_start = 0;
            }
            rf_set_tx_rx_off_auto_mode();
            blt_phyTest.tick_tx = reg_system_tick;
            // rf_start_fsm(FSM_STX, pkt_phytest, reg_system_tick);
            rf_start_stx(pkt_phytest, reg_system_tick);
        }
    }


    else if (blt_phyTest.cmd == PHY_CMD_RX) {
        if (rf_get_irq_status(FLD_RF_IRQ_RX)) {
            my_dump_str_data(PHY_DEBUG_FLAG, "phy_rx", &blt_phyTest.pkts, 2);
            CLEAR_ALL_RFIRQ_STATUS;
            u8 *raw_pkt = (u8 *)phytest_rx_fifo;
            bool pkt_ok;
            /* private packet: [4] length, [5..] payload, 2 bytes CRC */
            if (blt_phyTest_isPrivatePhy(phy_test_mode)) {
                pkt_ok = rf_pri_tpll_packet_crc_ok(raw_pkt) && (!(reg_rf_dec_err & 0xf0));
            } else
            {
                pkt_ok = rf_ble_packet_length_ok(raw_pkt) && rf_ble_packet_crc_ok(raw_pkt) && (REG_ADDR8(REG_BASEBAND_BASE_ADDR + 0x40) & 0xf0) == 0;
            }
            if (pkt_ok) {
                blt_phyTest.pkts++;
            }

            rf_set_tx_rx_off();
            rf_set_tx_rx_off_auto_mode();
            reg_rf_ll_rx_fst_timeout = (0x0fffffff);

            // rf_start_fsm(FSM_SRX, NULL, reg_system_tick + 50);
            rf_start_srx(reg_system_tick);
            // rf_set_rx_settle_time(85);
        }
    } else if (blt_phyTest.cmd == PHY_CMD_END) {

    }
#if LL_FEATURE_SUPPORT_HIGHER_DATA_THROUGHPUT
    else{
        blt_hdtPhyTest_main_loop();
    }
#endif

    return 0;
}

void blt_InitPhyTestDriver(rf_mode_e rf_mode)
{
    if (blt_phyTest_isPrivatePhy(phy_test_mode) && !blt_phyTest_isPrivatePhy(rf_mode)) {
    	rf_set_ble_1M_mode();
        blt_ll_phy_param_reset();
        rf_modem_rate_mode(RF_24M_MODEM_RATE);
    }

    if (rf_mode == RF_MODE_BLE_1M) {
        if (phy_test_mode != RF_MODE_BLE_1M) {
            my_dump_str_data(PHY_DEBUG_FLAG, "phy_test 1M mode", 0, 0);
            rf_ble_switch_phy(BLE_PHY_1M, 0); //rf_ble_set_1m_phy();
            phy_test_mode = RF_MODE_BLE_1M;
        }
    }
#if (LL_FEATURE_SUPPORT_LE_2M_PHY)
    else if (rf_mode == RF_MODE_BLE_2M) {
        if (phy_test_mode != RF_MODE_BLE_2M) {
            my_dump_str_data(PHY_DEBUG_FLAG, "phy_test 2M mode", 0, 0);
            rf_ble_switch_phy(BLE_PHY_2M, 0);
            phy_test_mode = RF_MODE_BLE_2M;
        }
    } 
#endif
#if (LL_FEATURE_SUPPORT_LE_CODED_PHY)
    else if (rf_mode == RF_MODE_LR_S2_500K) {
        if (phy_test_mode != RF_MODE_LR_S2_500K) {
            my_dump_str_data(PHY_DEBUG_FLAG, "phy_test coded_s2 mode", 0, 0);
            rf_ble_switch_phy(BLE_PHY_CODED, LE_CODED_S2);
            phy_test_mode = RF_MODE_LR_S2_500K;
        }
    } else if (rf_mode == RF_MODE_LR_S8_125K) {
        if (phy_test_mode != RF_MODE_LR_S8_125K) {
            my_dump_str_data(PHY_DEBUG_FLAG, "phy_test coded_s8 mode", 0, 0);
            rf_ble_switch_phy(BLE_PHY_CODED, LE_CODED_S8);
            phy_test_mode = RF_MODE_LR_S8_125K;
        }
    }
#endif

    else if (blt_phyTest_isPrivatePhy(rf_mode)) {
        /* always re-configure: rf_mode_init() of the test commands resets the modem clock to 24M */
        rf_modem_rate_mode(RF_48M_MODEM_RATE); //4M/6M require the 48M modem clock
        rf_pri_switch_phy(rf_mode);

        phy_test_mode = rf_mode;
    }


    if (blc_ll_getPhyTestStart()) {
        rf_pn_disable();
    }
}

#endif

