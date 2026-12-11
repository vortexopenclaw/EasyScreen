// relay_gate.c - pairing gate for the phone relay (NimBLE host internals; C, because the private host headers are C).
//
// NimBLE has no "a central wants to pair" callback: a Pairing Request is answered by the stack on its own. The relay must
// only accept new bonds while the display is in pairing mode (like the detector's own BT Pairing mode), so for every
// phone connection the Security Manager channel's receive function is wrapped: a Pairing Request arriving while the
// app says no is answered with "Pairing Not Supported" and never reaches the stack. Encryption with an existing bond
// (LTK) doesn't go through this channel, so bonded phones reconnect any time.
//
// It also marks the relay characteristics' client configuration descriptors (CCCD, 0x2902) as needing an encrypted
// link: NimBLE registers CCCDs as plain read/write whatever the characteristic's own permissions are.
#include <stdint.h>
#ifndef DEMO_MODE
#define DEMO_MODE 0
#endif
#if !DEMO_MODE && __has_include("nimble/nimble/host/src/ble_hs_priv.h")
#include "nimble/nimble/host/src/ble_hs_priv.h"
#include "nimble/nimble/host/include/host/ble_sm.h"

static ble_l2cap_rx_fn* g_orig_sm_rx = NULL;
static int (*g_allow)(uint16_t conn_handle) = NULL;
static void (*g_rejected)(uint16_t conn_handle) = NULL;

static int gate_sm_rx(struct ble_l2cap_chan* chan) {
  uint8_t op = 0;
  if (chan && chan->rx_buf && os_mbuf_copydata(chan->rx_buf, 0, 1, &op) == 0 && op == BLE_SM_OP_PAIR_REQ &&
      g_allow && !g_allow(chan->conn_handle)) {
    struct os_mbuf* txom = NULL;
    ble_hs_lock();                                // ble_sm_tx expects the host lock, like the stack's own callers
    struct ble_sm_pair_fail* cmd = (struct ble_sm_pair_fail*)ble_sm_cmd_get(BLE_SM_OP_PAIR_FAIL, sizeof(*cmd), &txom);
    if (cmd) {
      cmd->reason = BLE_SM_ERR_PAIR_NOT_SUPP;
      ble_sm_tx(chan->conn_handle, txom);
    }
    ble_hs_unlock();
    if (g_rejected) g_rejected(chan->conn_handle);
    return 0;                                     // the caller frees the request (ble_l2cap_remove_rx)
  }
  return g_orig_sm_rx ? g_orig_sm_rx(chan) : BLE_HS_ENOTSUP;
}

void relay_gate_set_callbacks(int (*allow)(uint16_t), void (*rejected)(uint16_t)) {
  g_allow = allow;
  g_rejected = rejected;
}

// Wraps the SM channel of one connection. Call from the connect callback (peripheral-role links only).
int relay_gate_install(uint16_t conn_handle) {
  int rc = -1;
  ble_hs_lock();
  struct ble_hs_conn* conn = ble_hs_conn_find(conn_handle);
  struct ble_l2cap_chan* ch = conn ? ble_hs_conn_chan_find_by_scid(conn, BLE_L2CAP_CID_SM) : NULL;
  if (ch) {
    if (ch->rx_fn != gate_sm_rx) {
      g_orig_sm_rx = ch->rx_fn;                   // ble_sm_rx, the same for every connection
      ch->rx_fn = gate_sm_rx;
    }
    rc = 0;
  }
  ble_hs_unlock();
  return rc;
}

// The CCCD NimBLE registers right after a characteristic's value attribute: require encryption to read or write it.
int relay_gate_protect_cccd(uint16_t val_handle) {
  struct ble_att_svr_entry* e = ble_att_svr_find_by_handle((uint16_t)(val_handle + 1));
  if (!e || ble_uuid_cmp(e->ha_uuid, BLE_UUID16_DECLARE(BLE_GATT_DSC_CLT_CFG_UUID16)) != 0) return -1;
  e->ha_flags |= BLE_ATT_F_READ_ENC | BLE_ATT_F_WRITE_ENC;
  return 0;
}
#endif
