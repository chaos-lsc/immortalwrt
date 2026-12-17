// SPDX-License-Identifier: GPL-2.0-only

#include <linux/nvmem-consumer.h>
#include <linux/unaligned.h>

#include "rt_config.h"
#include "hdev/hdev.h"

/* factory 中的校准单元包含 EEPROM、DCOC、5 GHz DPD 和 2.4 GHz DPD。 */
#define RM2100_CAL_LEN 0x4da8

NDIS_STATUS rtmp_nv_init(RTMP_ADAPTER *ad)
{
	struct device *dev = ((POS_COOKIE)ad->OS_Cookie)->pDev;
	struct _RTMP_CHIP_CAP *cap = hc_get_chip_cap(ad->hdev_ctrl);
	struct nvmem_cell *cell;
	size_t len;
	u8 *image;

	cap->ee_inited = 0;
	cell = nvmem_cell_get(dev, "eeprom");
	if (IS_ERR(cell))
		return dev_err_probe(dev, PTR_ERR(cell), "MT7615D EEPROM\n");
	image = nvmem_cell_read(cell, &len);
	nvmem_cell_put(cell);
	if (IS_ERR(image))
		return dev_err_probe(dev, PTR_ERR(image), "MT7615D calibration\n");

	if (len != RM2100_CAL_LEN || DCOC_OFFSET != EEPROM_SIZE ||
	    DPDPART2_OFFSET + TXDPD_IMAGE2_SIZE != len ||
	    get_unaligned_le16(image) != 0x7615 ||
	    !is_valid_ether_addr(image + 4)) {
		kfree(image);
		return dev_err_probe(dev, -EINVAL, "Invalid MT7615D calibration\n");
	}

	/* 驱动在关闭无线接口时释放 EEPROMImage，其余指针只引用同一块内存。 */
	kfree(ad->EEPROMImage);
	ad->EEPROMImage = image;
	ad->CalDCOCImage = image + DCOC_OFFSET;
	ad->CalDPDAPart1Image = image + DPDPART1_OFFSET;
	ad->CalDPDAPart2Image = image + DPDPART2_OFFSET;
	ad->bDPDReloaded = TRUE;
	ad->E2pCtrl.e2pCurMode = E2P_FLASH_MODE;
	ad->E2pCtrl.e2pSource = E2P_SRC_FROM_FLASH;
	cap->ee_inited = 1;
	return NDIS_STATUS_SUCCESS;
}

BOOLEAN rtmp_ee_flash_read_with_range(RTMP_ADAPTER *ad, UINT16 offset,
				      UINT16 len, UCHAR *dest)
{
	if (!hc_get_chip_cap(ad->hdev_ctrl)->ee_inited ||
	    offset > RM2100_CAL_LEN || len > RM2100_CAL_LEN - offset) {
		memset(dest, 0xff, len);
		return TRUE;
	}
	memcpy(dest, ad->EEPROMImage + offset, len);
	return !memchr_inv(dest, 0xff, len) || !memchr_inv(dest, 0, len);
}

BOOLEAN rtmp_ee_flash_read(RTMP_ADAPTER *ad, USHORT offset, USHORT *value)
{
	return rtmp_ee_flash_read_with_range(ad, offset, sizeof(*value),
					     (UCHAR *)value);
}

int rtmp_ee_flash_write(RTMP_ADAPTER *ad, USHORT offset, USHORT data)
{
	return -EROFS;
}

int rtmp_ee_flash_write_with_range(RTMP_ADAPTER *ad, USHORT start,
				   USHORT len, UCHAR *data)
{
	return -EROFS;
}
