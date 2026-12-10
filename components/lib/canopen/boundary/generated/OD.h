/*******************************************************************************
    Minimal object dictionary of the kb::canopen device node, in the form of the
    CANopenNode v4 object dictionary generator (OD.h; OD.c).

    This file stands in for the generated output until the object dictionary
    generator of ADR-0038 point 5 exists (work package K11). It is data, not
    logic: the communication objects the node needs to start, plus one
    manufacturer object (0x2000) that proves the binding of kb/canopen/od_binding.hpp.

      0x1000 device type            0x1005 COB-ID SYNC
      0x1001 error register         0x1006 communication cycle period
      0x1014 COB-ID EMCY            0x1016 consumer heartbeat time (1 entry)
      0x1017 producer heartbeat     0x1018 identity
      0x2000 manufacturer proof object (bound to a kb::canopen::OdU32Ref)

    No PDO is declared (OD_CNT_RPDO and OD_CNT_TPDO stay undefined, so the stack
    counts zero); the PDO code is built, the generator adds the objects.
*******************************************************************************/

#ifndef OD_H
#define OD_H

/*******************************************************************************
    Counters of OD objects
*******************************************************************************/
#define OD_CNT_NMT 1
#define OD_CNT_EM 1
#define OD_CNT_EM_PROD 1
#define OD_CNT_SYNC 1
#define OD_CNT_HB_CONS 1
#define OD_CNT_HB_PROD 1
#define OD_CNT_SDO_SRV 1

/*******************************************************************************
    Sizes of OD arrays
*******************************************************************************/
#define OD_CNT_ARR_1016 1

/*******************************************************************************
    OD data declaration of all groups
*******************************************************************************/
typedef struct {
    uint32_t x1000_deviceType;
    uint32_t x1005_COB_ID_SYNCMessage;
    uint32_t x1006_communicationCyclePeriod;
    uint32_t x1014_COB_ID_EMCY;
    uint8_t x1016_consumerHeartbeatTime_sub0;
    uint32_t x1016_consumerHeartbeatTime[OD_CNT_ARR_1016];
    uint16_t x1017_producerHeartbeatTime;
    struct {
        uint8_t highestSub_indexSupported;
        uint32_t vendor_ID;
        uint32_t productCode;
        uint32_t revisionNumber;
        uint32_t serialNumber;
    } x1018_identity;
} OD_PERSIST_COMM_t;

typedef struct {
    uint8_t x1001_errorRegister;
} OD_RAM_t;

#ifndef OD_ATTR_PERSIST_COMM
#define OD_ATTR_PERSIST_COMM
#endif
extern OD_ATTR_PERSIST_COMM OD_PERSIST_COMM_t OD_PERSIST_COMM;

#ifndef OD_ATTR_RAM
#define OD_ATTR_RAM
#endif
extern OD_ATTR_RAM OD_RAM_t OD_RAM;

#ifndef OD_ATTR_OD
#define OD_ATTR_OD
#endif
extern OD_ATTR_OD OD_t* OD;

/*******************************************************************************
    Object dictionary entries - shortcuts
*******************************************************************************/
#define OD_ENTRY_H1000 &OD->list[0]
#define OD_ENTRY_H1001 &OD->list[1]
#define OD_ENTRY_H1005 &OD->list[2]
#define OD_ENTRY_H1006 &OD->list[3]
#define OD_ENTRY_H1014 &OD->list[4]
#define OD_ENTRY_H1016 &OD->list[5]
#define OD_ENTRY_H1017 &OD->list[6]
#define OD_ENTRY_H1018 &OD->list[7]
#define OD_ENTRY_H1200 NULL /* no SDO server parameter object: the default COB-IDs 0x600+id and 0x580+id */
#define OD_ENTRY_H2000 &OD->list[8]

#endif /* OD_H */
