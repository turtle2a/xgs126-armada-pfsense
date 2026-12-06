/* SPDX-License-Identifier: GPL-2.0 */
/* 2026 turtle2a <354865938+turtle2a@users.noreply.github.com> */
/*
 * Register, structure and command names and values follow the Marvell and
 * Sophos GPL code in the Sophos open-source release: pcie_ep_armada,
 * netagent and pport. Credit: see Credits.md.
 */
/* xgs_armada: FreeBSD driver for the Armada PCIe endpoint (11ab:7080) on the XGS 126. */

#define	XA_BUILD	"2026-12-06-p11"

#include <sys/param.h>
#ifdef XGS_KERN_VERSION

#undef __FreeBSD_version
#define __FreeBSD_version XGS_KERN_VERSION
#endif
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/bus.h>
#include <sys/malloc.h>
#include <sys/rman.h>
#include <sys/sbuf.h>
#include <sys/sysctl.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/sx.h>
#include <sys/callout.h>
#include <sys/endian.h>
#include <sys/epoch.h>
#include <sys/mbuf.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/taskqueue.h>

#include <net/bpf.h>
#include <net/if.h>
#include <net/if_var.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <net/ethernet.h>
#include <net/vnet.h>

#include <netinet/in.h>

#include <machine/bus.h>
#include <machine/resource.h>

#include <dev/pci/pcireg.h>
#include <dev/pci/pcivar.h>

#define	XA_VENDOR_ID		0x11ab
#define	XA_DEVICE_ID		0x7080

/* BAR0 = giu then nwa; BAR2 = ctrl, mvmgmt, rpc, with the facility map at its end; BAR4 = debug. */
#define	XA_CTRL_WIN_SIZE	0x104000U	/* ctrl + facility-map window, at the end of BAR2 */
#define	XA_FMAP_WIN_SIZE	0x2000U		/* facility-map sub-window */
#define	XA_CTRL_COOKIE		0xafacafacU
#define	XA_FMAP_MAGIC		0xd0fac10dU	/* NPU_BARMAP_COOKIE */
#define	XA_FMAP_VERSION		5U		/* NPU_BARMAP_VERSION 0.5 */
#define	XA_FMAP_ENTRIES		5U
#define	XA_FMAP_ENTRY_SIZE	16U		/* bar, type, offset, size */

#define	XA_POLL_RETRIES		1000		/* about 1 s at 1 ms each */

/*
 * Handshake word, ctrl window + 4. The target owns bits 0 and 2, the host bits 1 and 3. Bit 3 is
 * a heartbeat the target clears, so the host sets it again for as long as the device is in use.
 */
#define	XA_HS_OFFSET		4U
#define	XA_HS_TARGET_INIT_DONE	0x1U
#define	XA_HS_HOST_CONF_DONE	0x2U
#define	XA_HS_TARGET_H2T_READY	0x4U
#define	XA_HS_HOST_ALIVE	0x8U

/* The endpoint's DMA engines take 36-bit addresses. */
#define	XA_DMA_MAXADDR		0xfffffffffULL

/*
 * mvmgmt facility: the control link to the NPU. Its window is the ctrl window + 0x1000. The NPU
 * shows a pattern, the host acknowledges it, publishes the bus addresses of its rx and tx control
 * structures and clears the pattern word. The link then comes up through the arm word: the host
 * writes 0x80, then 0x82 once its rings are ready, and the NPU answers 0x83.
 */
#define	XA_MG_WIN_OFFSET	0x1000U
#define	XA_MG_RX_CTRL		0x00U
#define	XA_MG_TX_CTRL		0x08U
#define	XA_MG_ARM		0x10U
#define	XA_MG_ACTIVE		0x14U
#define	XA_MG_PATTERN		0x18U
#define	XA_MG_PATTERN_WAIT	0xaa55aa55U
#define	XA_MG_PATTERN_ACK	0xbb66bb66U
#define	XA_MG_ARM_VALUE		0x80U
#define	XA_MG_LINK_RINGS_READY	0x82U
#define	XA_MG_LINK_UP		0x83U
#define	XA_MG_ACTIVE_VALUE	0x01U
#define	XA_MG_RING_CNT		1024U
#define	XA_MG_BUF_SIZE		0x2800U
#define	XA_MG_MTU		9600U
#define	XA_MG_READY_MAGIC	0x1234567U
#define	XA_MG_DESC_OWN		0x80000000U
#define	XA_MG_DESC_DONE		0x01000000U
#define	XA_MG_POLL_MS		8
#define	XA_MG_PATTERN_WARN_S	5

/* One ring descriptor, 0x20 bytes. */
struct xa_mg_desc {
	uint32_t	flags;
	uint32_t	len;
	uint64_t	phys;
	uint64_t	virt;
	uint64_t	rsvd18;
};
CTASSERT(sizeof(struct xa_mg_desc) == 32);

/* Per-ring control structure, 0x30 bytes; its bus address is what the NPU is given. */
struct xa_mg_ctrl {
	uint64_t	desc_virt;
	uint64_t	rsvd08;
	uint32_t	count;
	uint32_t	mask;
	uint32_t	prod_idx;
	uint32_t	cons_idx;
	uint32_t	ready;
	uint32_t	rsvd24;
	uint64_t	desc_dma;
};
CTASSERT(sizeof(struct xa_mg_ctrl) == 0x30);

struct xa_dma {
	bus_dma_tag_t	tag;
	bus_dmamap_t	map;
	void		*vaddr;
	bus_addr_t	paddr;
	bus_size_t	size;
};

struct xa_mg_ring {
	struct xa_dma		ctrl_mem, desc_mem;
	struct xa_dma		*buf;		/* one per descriptor */
	struct xa_mg_ctrl	*ctrl;
	struct xa_mg_desc	*desc;
	uint32_t		count;
	uint32_t		local_cons;	/* tx only: the NPU never writes tx cons back */
};

/*
 * giu facility, BAR0 offset 0: the management command and notification rings and the data
 * queues. Offsets follow struct agnic_config_mem of the published GPL source (pcie_ep_armada).
 */
#define	XA_GIU_WIN_SIZE		0x4000U
#define	XA_GIU_STATUS		0x00U
#define	XA_GIU_ST_DEV_READY		0x1U
#define	XA_GIU_ST_HOST_MGMT_READY	0x2U
#define	XA_GIU_ST_DEV_MGMT_READY	0x4U
#define	XA_GIU_CMD_Q_ADDR	0x10U
#define	XA_GIU_CMD_Q_PROD	0x18U
#define	XA_GIU_CMD_Q_CONS	0x1cU
#define	XA_GIU_CMD_Q_LEN	0x20U
#define	XA_GIU_NOTIF_Q_ADDR	0x28U
#define	XA_GIU_NOTIF_Q_PROD	0x30U
#define	XA_GIU_NOTIF_Q_CONS	0x34U
#define	XA_GIU_NOTIF_Q_LEN	0x38U
#define	XA_GIU_VF_BAR0_OFF	0x40U
#define	XA_GIU_VF_BAR2_OFF	0x48U
#define	XA_GIU_DEV_USE_SIZE	0x58U
#define	XA_GIU_RING_LEN		256U
#define	XA_GIU_DESC_SIZE	64U

/* management command descriptor: 8 B header + 56 B data */
#define	XA_MGMT_DATA_LEN	56U
#define	XA_MGMT_RESP_LEN	(2 * XA_MGMT_DATA_LEN)
#define	XA_MGMT_TIMEOUT_MS	1000
#define	XA_AC_PF_MANAGER	2
#define	XA_CDT_PF		1
#define	XA_CMD_ID_NOTIFICATION	0xffffU
#define	XA_CMD_FLAG_NO_RESP	0x20U
#define	XA_BUF_POS(f)		(((f) >> 6) & 3)
#define	XA_BUF_POS_SINGLE	0
#define	XA_BUF_POS_FIRST_MID	1
#define	XA_BUF_POS_LAST		2
#define	XA_CC_PF_INIT			1
#define	XA_CC_PF_INIT_DONE		2
#define	XA_CC_PF_EGRESS_TC_ADD		3
#define	XA_CC_PF_EGRESS_DATA_Q_ADD	4
#define	XA_CC_PF_INGRESS_TC_ADD		5
#define	XA_CC_PF_INGRESS_DATA_Q_ADD	6
#define	XA_CC_PF_ENABLE			7
#define	XA_CC_PF_MGMT_ECHO		9
#define	XA_CC_PF_MAC_ADDR		13
#define	XA_CC_PF_PROMISC		14
#define	XA_CC_PF_MC_PROMISC		15
#define	XA_CC_PF_MTU			16
#define	XA_CC_GET_CAPABILITIES		30
#define	XA_NC_PF_LINK_CHANGE		1
#define	XA_NC_PF_KEEP_ALIVE		2

struct xa_cmd_desc {
	uint16_t	cmd_idx;
	uint16_t	app_code;
	uint8_t		cmd_code;
	uint8_t		client_id;
	uint8_t		client_type;
	uint8_t		flags;		/* bits 6-7 buf_pos, bit 5 no_resp */
	uint8_t		data[XA_MGMT_DATA_LEN];
} __packed;
CTASSERT(sizeof(struct xa_cmd_desc) == XA_GIU_DESC_SIZE);

/*
 * Data queues. The ring index words follow the four management words in the giu window:
 * rx 4/5, tx 6/7, bp 8/9 (prod/cons); further queues take four words each from 10.
 */
#define	XA_DQ_MAXRXQ		4U
#define	XA_DQ_RING_LEN		2048U
#define	XA_DQ_PKT_PAD		64U
#define	XA_DQ_RXTX_DESC		32U
#define	XA_DQ_BP_DESC		16U
#define	XA_DQ_IDX_RX_PROD	4U
#define	XA_DQ_IDX_TX_PROD	6U
#define	XA_DQ_IDX_BP_PROD	8U
#define	XA_DQ_BP_FILL		(XA_DQ_RING_LEN - 1U)
#define	XA_DQ_RX_BUDGET		512U
#define	XA_DQ_TXSLOTS		1024U
#define	XA_DQ_TXSLOT_SZ		2048U
#define	XA_DESC_PKT_OFFSET	0x04U
#define	XA_DESC_BYTE_CNT	0x06U
#define	XA_DESC_BUFFER_ADDR	0x10U
#define	XA_DESC_COOKIE		0x18U
#define	XA_TXD_GEN_L4_CSUM_NOT	0x00004000U
#define	XA_TXD_GEN_IPV4_CSUM_DIS 0x00008000U
#define	XA_TXD_L4_UDP		(1U << 24)
#define	XA_TXD_L4_OTHER		(2U << 24)
#define	XA_TXD_L3_IPV6		(1U << 26)
#define	XA_TXD_L3_OTHER		(2U << 26)
#define	XA_TXD_SG_SINGLE_ENTRY	(3U << 28)
/* every frame on the data queues carries a be16 port tag and 64 B of metadata in front */
#define	XA_PPORT_HLEN		2U
#define	XA_PPORT_META		64U
#define	XA_PPORT_TAGLEN		(XA_PPORT_HLEN + XA_PPORT_META)
#define	XA_PORT_MTU		1500U
#define	XA_PF_MTU		9216U

struct xa_bp_desc {
	uint64_t	buff_addr_phys;
	uint64_t	buff_cookie;
};
CTASSERT(sizeof(struct xa_bp_desc) == XA_DQ_BP_DESC);

/* nwa facility, BAR0 + 0x4000: the front ports' mailbox (struct nwa_regs). */
#define	XA_NWA_WIN_OFFSET	0x4000U
#define	XA_NWA_WIN_SIZE		0x10000U
#define	XA_NWA_READY_MAGIC	0xcafebabeU
#define	XA_NWA_READY_LEN	0x34U
#define	XA_NWA_REG_CMD_OFFS	0x04U
#define	XA_NWA_REG_CMD_LEN	0x08U
#define	XA_NWA_REG_REQ_CTL	0x18U
#define	XA_NWA_REG_REQ_LEN	0x1cU
#define	XA_NWA_REG_RCV_CTL	0x20U
#define	XA_NWA_REG_RCV_LEN	0x24U
#define	XA_NWA_REG_EVT_RD_IDX	0x28U
#define	XA_NWA_REG_EVT_WR_IDX	0x2cU
#define	XA_NWA_F_REQ_SENT	1U
#define	XA_NWA_F_REPL_RCVD	2U
#define	XA_NWA_F_REPL_SENT	1U
#define	XA_NWA_MSG_SWITCH_INIT		1U
#define	XA_NWA_MSG_PORT_ATTR_SET	3U
#define	XA_NWA_MSG_PORT_ATTR_GET	4U
#define	XA_NWA_MSG_ALL_COMB_PORT_INFO	69U
#define	XA_NWA_ATTR_STATE	0U
#define	XA_NWA_ATTR_OPER_STATE	1U
#define	XA_NWA_ATTR_MTU		2U
#define	XA_NWA_ATTR_MAC		3U
#define	XA_NWA_ATTR_SPEED	4U
#define	XA_NWA_ATTR_PROMISC	69U
#define	XA_NWA_ATTR_ALLMULTI	70U
#define	XA_NWA_ATTR_FEATURES	71U
#define	XA_NWA_PORT_SZ		20U
#define	XA_NWA_REPLY_MAX	2048U
#define	XA_NWA_MNG_PORT_FLAG	0x1U
#define	XA_NWA_LAG_PORT_FLAG	0x2U
#define	XA_NWA_PORT_IS_EXT(f)	(((f) & (XA_NWA_MNG_PORT_FLAG | XA_NWA_LAG_PORT_FLAG)) == \
				    XA_NWA_MNG_PORT_FLAG)
#define	XA_PPORT_HW_F_MASK	3U
#define	XA_NWA_AFTER_LINK_S	6
#define	XA_NWA_LINK_WAIT_S	90
#define	XA_MAX_PORTS		16U

/*
 * rpc facility, ctrl window + 0x2000: a state block and 16 B command descriptors in the window,
 * payloads in host DMA buffers, one host-to-target doorbell. Used here to register each port's
 * logical interface (LIF) and its tag; the NPU delivers a port's traffic only once it has both.
 */
#define	XA_RPC_WIN_OFFSET	0x2000U
#define	XA_RPC_STATE_MAGIC	0xd7d3ab00U
#define	XA_RPC_STATE_SIZE	232U
#define	XA_RPC_STATE_SIZE_Q	(XA_RPC_STATE_SIZE / 8)
#define	XA_RPC_RING_LO_OFFSET	72U
#define	XA_RPC_RING_SIZE	32U
#define	XA_RPC_DESC_PER_RING	256U
#define	XA_RPC_BAR_DESC_SIZE	16U
#define	XA_RPC_DATA_MAX		4096U
#define	XA_RPC_USERDATA_MAX	(XA_RPC_DATA_MAX - 32U)
#define	XA_RPC_AGG_BUF_SIZE	(XA_RPC_DESC_PER_RING * XA_RPC_DATA_MAX / 2)
#define	XA_RPC_BUF_DESC_SIZE	8U
#define	XA_RPC_DESC_NO_AGG_DMA	2U
#define	XA_RPC_RC_ERRNO_BIT	0x8000U
#define	XA_RPC_HI_RING_OFFSET	(XA_RPC_RING_LO_OFFSET + XA_RPC_RING_SIZE)
#define	XA_RPC_HI_DESC_OFFSET	(XA_RPC_STATE_SIZE + XA_RPC_DESC_PER_RING * XA_RPC_BAR_DESC_SIZE)
#define	XA_RPC_CMD_FW_STATE_REV_SET	0
#define	XA_RPC_CMD_FW_L3_FWD_STATE_REV_SET	1
#define	XA_RPC_CMD_FW_CFG_PARAMS_SET	2
#define	XA_RPC_CMD_LIF_ADD_UPDATE	3
#define	XA_RPC_CMD_PPORT_UPDATE		5
#define	XA_RPC_CMD_NHOP_PROGRAM		6
#define	XA_RPC_CMD_MFLOW_PROGRAM	8
#define	XA_RPC_CMD_FLOW_CREATE_FP	10
#define	XA_RPC_CMD_CONN_RECLAIM_FP	16
#define	XA_RPC_CMD_ADD_LIVE_UID		18
#define	XA_LIF_FWD_MODE_L2		1U
#define	XA_NHOP_FLAG_L3			0x01U
#define	XA_FP_CONN_VERDICT_CUT_THRU	2U
#define	XA_FP_CONN_VALID		1U
#define	XA_FP_MF_ACTIVE			2U
#define	XA_FP_MF_ACT_FWD		1U
#define	XA_FP_MFLOW_IDENT_MASK		0x7fffffffU	/* id and revision, without the valid bit */
#define	XA_FP_SLOTS			32U
#define	XA_FP_MAX_FLOWS		16
#define	XA_FP_HALF_S			5	/* a connection seen in one direction only is kept this long */
#define	XA_FP_WS_SZ			256U
#define	XA_FP_TAG_NPU			0x00feU	/* the NPU's own test frames, not a port */
#define	XA_FP_MTAG_COOKIE		0x58474131U
#define	XA_FP_MTAG_FLOW			1
#define	XA_RPC_CMD_PLATFORM_READ	36
#define	XA_FP_FW_CFG_OFFLOAD		0x001U
#define	XA_META_FP2SP_MAGIC		0xb44399a2U
#define	XA_META_FP2SP_FLOW_VALID	0x01U
#define	XA_CTRL_H2T_DBELL_CNT	8U
#define	XA_CTRL_H2T_DBELL_MSG	16U
#define	XA_LIF_FWD_MODE_L3	2U
#define	XA_LIF_M_ADMIN_DISABLED	0x0008U
#define	XA_LIF_M_UPDATE		0x000fU
#define	XA_SP2FP_RC_INVALID_PARAMETER	1
#define	XA_FP_PI_MAX		512U

struct xa_softc;

struct xa_buf {
	bus_dmamap_t	map;
	void		*vaddr;
	bus_addr_t	paddr;
};

struct xa_rxq {
	struct xa_dma	rx, bp;
	struct xa_buf	*buf;
	uint32_t	idx_rx, idx_bp;
	uint32_t	rx_cons, bp_prod;
	uint64_t	rx_pkts;
};

/*
 * Flow offload. The NPU names, in the rx metadata, the flow each frame belongs to. A received
 * IPv4 TCP or UDP frame gets a tag with that id and its addresses and ports as they came in.
 * When the stack sends the same frame out of another port, after the firewall's NAT and
 * routing, the tag is still on it: the two views give the translation, the egress port and
 * the next hop's addresses. A slot is the host's copy of one connection handed to the NPU.
 */
struct xa_fp_tuple {
	uint32_t	saddr, daddr;	/* network order */
	uint16_t	sport, dport;
	uint8_t		proto;
};

struct xa_fp_tag {
	struct m_tag	tag;
	uint32_t	ident;
	struct xa_fp_tuple t;
	uint8_t		lif;
};

struct xa_fp_dir {
	uint32_t	want;		/* id on the latest forwarded frame */
	uint32_t	prog;		/* id programmed in the NPU, 0 = none */
	int		t_prog;
	bool		pending;
	uint8_t		lif;		/* egress */
	uint16_t	mtu;
	uint8_t		dmac[ETHER_ADDR_LEN], smac[ETHER_ADDR_LEN];
};

/* TCP window scale offered in a SYN, by the addresses and ports the SYN arrived with */
struct xa_fp_ws {
	struct xa_fp_tuple t;
	uint8_t		ws;
	bool		valid;
};

struct xa_fp_slot {
	bool		used, created, dead;
	uint16_t	rev;
	int		t_seen;
	bool		have[2];
	bool		ws_ok[2];
	uint8_t		ws[2];		/* window scale of each direction's sender */
	struct xa_fp_tuple in[2], out[2];	/* per direction: as received, as sent */
	struct xa_fp_dir d[2];
};

struct xa_port {
	struct xa_softc	*sc;
	if_t		ifp;
	struct ifmedia	media;
	uint32_t	tag;
	uint32_t	flags;
	uint32_t	max_mtu;
	uint32_t	speed;
	uint8_t		mac[ETHER_ADDR_LEN];
	bool		hw_open;
	bool		hw_promisc;
	bool		link;
	uint8_t		lif;		/* interface id on the NPU: the port's place in the port list */
	bool		lif_added;
	bool		lif_l2;
	int		lif_ret, pp_ret;
};

static SYSCTL_NODE(_hw, OID_AUTO, xgs_armada, CTLFLAG_RD | CTLFLAG_MPSAFE, 0, "XGS Armada endpoint");

static int xa_autostart = 1;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, autostart, CTLFLAG_RDTUN, &xa_autostart, 0,
    "read the facility map and do the handshake when the driver attaches (default on)");
static int xa_heartbeat_ms = 1000;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, heartbeat_ms, CTLFLAG_RWTUN, &xa_heartbeat_ms, 0,
    "interval of the host-alive heartbeat in milliseconds (default 1000)");
static int xa_mvmgmt = 1;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, mvmgmt, CTLFLAG_RDTUN, &xa_mvmgmt, 0,
    "bring the control link (mvmgmt0) up after the handshake (default on)");
static int xa_datapath = 1;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, datapath, CTLFLAG_RDTUN, &xa_datapath, 0,
    "bring the data queues and the front ports up (default on)");
static int xa_rx_queues = 4;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, rx_queues, CTLFLAG_RDTUN, &xa_rx_queues, 0,
    "ingress queues, 1 to 4 (default 4)");
static int xa_poll_idle_ms = 1;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, poll_idle_ms, CTLFLAG_RWTUN, &xa_poll_idle_ms, 0,
    "rx poll interval in milliseconds while no frames arrive (default 1)");
static int xa_boot_hold_s = 300;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, boot_hold_s, CTLFLAG_RDTUN, &xa_boot_hold_s, 0,
    "when loaded at boot, hold the boot until the port interfaces exist, at most this many "
    "seconds (default 300; 0 = do not hold)");
static int xa_rpc_lif = 1;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, rpc_lif, CTLFLAG_RWTUN, &xa_rpc_lif, 0,
    "register each port's logical interface and tag with the NPU when it opens (default on)");
static int xa_fp_enable = 0;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_enable, CTLFLAG_RDTUN, &xa_fp_enable, 0,
    "switch the NPU's flow offload on at start-up (default 0). Stage 1: the NPU is told to "
    "offload and names the flows it sees; no flow is handed to it yet");
static int xa_fp_cfg = 0x27;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_cfg, CTLFLAG_RDTUN, &xa_fp_cfg, 0,
    "firewall configuration word sent with fp_enable (default 0x27; bit 0 = offload)");
static int xa_fp_max_flows = 8;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_max_flows, CTLFLAG_RWTUN, &xa_fp_max_flows, 0,
    "connections handed to the NPU at one time (default 8, at most 16; 0 = none)");
static int xa_fp_bridge_ctl = 0xe;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_bridge_ctl, CTLFLAG_RWTUN, &xa_fp_bridge_ctl, 0,
    "rewrite bits sent with each flow (default 0xe)");
static int xa_fp_mflow_to = 0;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_mflow_to, CTLFLAG_RWTUN, &xa_fp_mflow_to, 0,
    "flow timeout in seconds sent with each flow; 0 = the NPU's default");
static int xa_fp_idle_s = 300;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_idle_s, CTLFLAG_RWTUN, &xa_fp_idle_s, 0,
    "take a connection back from the NPU when the host has seen none of it for this many "
    "seconds (default 300)");
static int xa_fp_lif_l2 = 1;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, fp_lif_l2, CTLFLAG_RDTUN, &xa_fp_lif_l2, 0,
    "with fp_enable, register promiscuous ports (bridge members) in layer-2 mode (default 1)");
static int xa_nwa_wait_s = 900;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, nwa_wait_s, CTLFLAG_RWTUN, &xa_nwa_wait_s, 0,
    "seconds to wait for the port agent before giving up (default 900)");
static int xa_mvmgmt_wait_s = 600;
SYSCTL_INT(_hw_xgs_armada, OID_AUTO, mvmgmt_wait_s, CTLFLAG_RWTUN, &xa_mvmgmt_wait_s, 0,
    "seconds to wait for the control link pattern before giving up (default 600)");

struct xa_fmap_entry {
	uint32_t	bar;	/* 0 = BAR0, 1 = BAR2 */
	uint32_t	type;	/* facility id */
	uint32_t	offset;	/* offset within the named BAR */
	uint32_t	size;
};

struct xa_softc {
	device_t		dev;
	struct resource		*bar0, *bar2, *bar4;
	int			rid0, rid2, rid4;
	bus_size_t		bar2_len;
	bus_size_t		ctrl_off;	/* ctrl window in BAR2 */
	bus_size_t		fmap_off;	/* facility map in BAR2 */
	struct mtx		lock;
	struct callout		hb;
	bool			started;
	bool			fmap_ok;
	bool			hs_ok;
	bool			hb_on;
	uint32_t		cookie;
	uint32_t		fmap_version;
	uint32_t		fmap_magic;
	uint32_t		hs_first;	/* handshake word as found */
	uint32_t		hs_set;		/* ... and as read back after the host bits were set */
	uint64_t		hb_count;
	int			last_err;
	struct xa_fmap_entry	fmap[XA_FMAP_ENTRIES];

	struct taskqueue	*tq;
	struct task		mg_init_task;
	struct timeout_task	mg_poll_task;
	struct mtx		mg_tx_lock;
	struct xa_mg_ring	mg_rx, mg_tx;
	bus_size_t		mg_off;		/* mvmgmt window in BAR2 */
	if_t			mg_ifp;
	int			mg_stage;	/* 0 none, 1 waiting, 2 acked, 3 published, 4 open, 5 link up */
	int			mg_err;
	bool			mg_published;	/* the NPU holds our ring addresses */
	bool			mg_poll_on;
	bool			mg_link_up;
	uint32_t		mg_pattern;
	uint64_t		mg_rx_pkts, mg_tx_pkts, mg_rx_drop, mg_tx_drop;

	struct taskqueue	*ctq;		/* control thread: commands that wait for the NPU */
	struct task		dp_init_task;
	struct task		port_task;
	struct timeout_task	dp_poll_task;
	struct timeout_task	link_task;
	struct sx		mgmt_lock;	/* the giu command and notification rings */
	struct mtx		dq_tx_lock;
	struct xa_dma		giu_cmd, giu_notif;
	uint32_t		dus;		/* dev_use_size: where the index words start */
	uint16_t		mgmt_idx;
	bool			giu_published;
	bool			giu_ready;
	bool			giu_link_up;
	bool			giu_link_nudge;
	int			giu_link_ticks;
	uint64_t		ka_count;
	uint32_t		dq_buf_sz;
	uint8_t			dq_dma_engines;
	uint32_t		dq_nq;
	bus_dma_tag_t		rxbuf_tag;
	struct xa_rxq		dq_q[XA_DQ_MAXRXQ];
	struct xa_dma		dq_tx, dq_txx[XA_DQ_MAXRXQ], dq_txs;
	uint32_t		dq_tx_prod;
	bool			dq_enabled;
	bool			dp_poll_on;
	bool			nwa_ready;
	int			dp_stage;	/* 1 giu, 2 mgmt rings, 3 queues, 4 enabled, 5 nwa ready, 6 ports */
	int			dp_err;
	char			dp_what[48];
	struct xa_port		port[XA_MAX_PORTS];
	uint32_t		nports;
	uint64_t		rx_total, rx_notag, rx_badcookie, rx_down, tx_total, tx_drop;
	struct intr_config_hook	hook;		/* holds the boot until the ports exist */
	bool			hook_on;
	int			hook_start;
	struct sx		rpc_lock;
	struct xa_dma		rpc_buf[2];
	uint64_t		rpc_posted;
	bool			rpc_ready, rpc_failed, fp_started, fp_active;
	int			fp_ret[3], fp_rc_luid;
	uint32_t		fp_cfg_sent, fp_rx_last_flow;
	uint64_t		fp_rx_meta, fp_rx_flow, fp_tagged, fp_tx_echo;
	struct mtx		fp_lock;	/* fp_slot */
	struct timeout_task	fp_task;
	struct xa_fp_slot	fp_slot[XA_FP_SLOTS];
	struct xa_fp_ws		fp_ws[XA_FP_WS_SZ];
	uint64_t		fp_npu_frames, fp_no_ws;
	uint32_t		fp_n_nhop, fp_n_create, fp_n_mflow, fp_n_reclaim, fp_n_err;
	int			fp_rc_nhop, fp_rc_create, fp_rc_mflow, fp_rc_reclaim;
	int			fp_pi_ret;
	uint32_t		fp_pi_len;
	uint8_t			fp_pi[XA_FP_PI_MAX];
	bool			stopping;
};

static uint32_t
xa_ctrl_read(struct xa_softc *sc, bus_size_t off)
{
	return (bus_read_4(sc->bar2, sc->ctrl_off + off));
}

static void
xa_ctrl_write(struct xa_softc *sc, bus_size_t off, uint32_t v)
{
	bus_write_4(sc->bar2, sc->ctrl_off + off, v);
}

/* The facility map the endpoint publishes at the end of BAR2. */
static int
xa_read_fmap(struct xa_softc *sc)
{
	uint32_t i;

	if (sc->bar2_len < XA_CTRL_WIN_SIZE)
		return (EINVAL);
	sc->ctrl_off = sc->bar2_len - XA_CTRL_WIN_SIZE;
	sc->fmap_off = sc->bar2_len - XA_FMAP_WIN_SIZE;

	for (i = 0; i < XA_POLL_RETRIES; i++) {
		sc->cookie = xa_ctrl_read(sc, 0);
		if (sc->cookie == XA_CTRL_COOKIE)
			break;
		pause("xactl", MAX(1, hz / 1000));
	}
	if (sc->cookie != XA_CTRL_COOKIE) {
		device_printf(sc->dev, "ctrl cookie not seen: %#010x\n", sc->cookie);
		return (ETIMEDOUT);
	}
	device_printf(sc->dev, "ctrl cookie %#010x, handshake %#010x\n", sc->cookie,
	    xa_ctrl_read(sc, XA_HS_OFFSET));

	sc->fmap_version = bus_read_4(sc->bar2, sc->fmap_off);
	sc->fmap_magic = bus_read_4(sc->bar2, sc->fmap_off + 4);
	if (sc->fmap_magic != XA_FMAP_MAGIC || sc->fmap_version != XA_FMAP_VERSION) {
		device_printf(sc->dev, "facility-map mismatch: version=%u magic=%#010x\n",
		    sc->fmap_version, sc->fmap_magic);
		return (EINVAL);
	}
	device_printf(sc->dev, "facility map version %u, %u entries\n", sc->fmap_version,
	    XA_FMAP_ENTRIES);
	for (i = 0; i < XA_FMAP_ENTRIES; i++) {
		bus_size_t e = sc->fmap_off + 8 + i * XA_FMAP_ENTRY_SIZE;

		sc->fmap[i].bar = bus_read_4(sc->bar2, e);
		sc->fmap[i].type = bus_read_4(sc->bar2, e + 4);
		sc->fmap[i].offset = bus_read_4(sc->bar2, e + 8);
		sc->fmap[i].size = bus_read_4(sc->bar2, e + 12);
		device_printf(sc->dev, "  %u) BAR%d type=%u offset=%#08x size=%#08x\n", i,
		    sc->fmap[i].bar != 0 ? 2 : 0, sc->fmap[i].type, sc->fmap[i].offset,
		    sc->fmap[i].size);
	}
	sc->fmap_ok = true;
	return (0);
}

/*
 * Wait for the target's init bit, then raise the host's two bits. The other bits are written
 * back as found, so the target's are not lost.
 */
static int
xa_handshake(struct xa_softc *sc)
{
	uint32_t hs = 0;
	int i;

	for (i = 0; i < XA_POLL_RETRIES; i++) {
		hs = xa_ctrl_read(sc, XA_HS_OFFSET);
		if ((hs & XA_HS_TARGET_INIT_DONE) != 0)
			break;
		pause("xahs", MAX(1, hz / 1000));
	}
	sc->hs_first = hs;
	if ((hs & XA_HS_TARGET_INIT_DONE) == 0) {
		device_printf(sc->dev, "target init not seen, handshake=%#x\n", hs);
		return (ETIMEDOUT);
	}
	xa_ctrl_write(sc, XA_HS_OFFSET, hs | XA_HS_HOST_CONF_DONE | XA_HS_HOST_ALIVE);
	sc->hs_set = xa_ctrl_read(sc, XA_HS_OFFSET);
	device_printf(sc->dev, "handshake: host conf done, handshake now %#x\n", sc->hs_set);
	sc->hs_ok = true;
	return (0);
}

static void
xa_heartbeat(void *arg)
{
	struct xa_softc *sc = arg;
	int ms = xa_heartbeat_ms;

	mtx_assert(&sc->lock, MA_OWNED);
	if (!sc->hb_on)
		return;
	xa_ctrl_write(sc, XA_HS_OFFSET, xa_ctrl_read(sc, XA_HS_OFFSET) | XA_HS_HOST_ALIVE);
	sc->hb_count++;
	if (sc->hook_on && (int)(ticks - sc->hook_start) > xa_boot_hold_s * hz) {
		sc->hook_on = false;
		config_intrhook_disestablish(&sc->hook);
		device_printf(sc->dev, "boot hold released: %d s passed without the ports\n",
		    xa_boot_hold_s);
	}
	if (ms < 50)
		ms = 50;
	callout_reset(&sc->hb, MAX(1, (int)((int64_t)ms * hz / 1000)), xa_heartbeat, sc);
}

static void
xa_dma_cb(void *arg, bus_dma_segment_t *segs, int nseg, int error)
{
	if (error == 0 && nseg == 1)
		*(bus_addr_t *)arg = segs[0].ds_addr;
}

static void
xa_dma_free(struct xa_dma *m)
{
	if (m->paddr != 0)
		bus_dmamap_unload(m->tag, m->map);
	if (m->vaddr != NULL)
		bus_dmamem_free(m->tag, m->vaddr, m->map);
	if (m->tag != NULL)
		bus_dma_tag_destroy(m->tag);
	memset(m, 0, sizeof(*m));
}

static int
xa_dma_alloc(struct xa_softc *sc, struct xa_dma *m, bus_size_t size)
{
	int err;

	memset(m, 0, sizeof(*m));
	err = bus_dma_tag_create(bus_get_dma_tag(sc->dev), PAGE_SIZE, 0, XA_DMA_MAXADDR,
	    BUS_SPACE_MAXADDR, NULL, NULL, size, 1, size, 0, NULL, NULL, &m->tag);
	if (err != 0)
		return (err);
	err = bus_dmamem_alloc(m->tag, &m->vaddr, BUS_DMA_WAITOK | BUS_DMA_ZERO |
	    BUS_DMA_COHERENT, &m->map);
	if (err != 0) {
		m->vaddr = NULL;
		goto fail;
	}
	err = bus_dmamap_load(m->tag, m->map, m->vaddr, size, xa_dma_cb, &m->paddr,
	    BUS_DMA_NOWAIT);
	if (err != 0 || m->paddr == 0) {
		m->paddr = 0;
		err = err != 0 ? err : ENOMEM;
		goto fail;
	}
	m->size = size;
	return (0);
fail:
	xa_dma_free(m);
	return (err);
}

static uint32_t
xa_mg_read(struct xa_softc *sc, bus_size_t off)
{
	return (bus_read_4(sc->bar2, sc->mg_off + off));
}

static void
xa_mg_write(struct xa_softc *sc, bus_size_t off, uint32_t v)
{
	bus_write_4(sc->bar2, sc->mg_off + off, v);
}

static void
xa_mg_free_ring(struct xa_mg_ring *r)
{
	uint32_t i;

	if (r->buf != NULL) {
		for (i = 0; i < r->count; i++)
			xa_dma_free(&r->buf[i]);
		free(r->buf, M_DEVBUF);
		r->buf = NULL;
	}
	xa_dma_free(&r->desc_mem);
	xa_dma_free(&r->ctrl_mem);
	r->desc = NULL;
	r->ctrl = NULL;
}

static int
xa_mg_alloc_ring(struct xa_softc *sc, struct xa_mg_ring *r)
{
	uint32_t i;
	int err;

	r->count = XA_MG_RING_CNT;
	err = xa_dma_alloc(sc, &r->ctrl_mem, sizeof(struct xa_mg_ctrl));
	if (err == 0)
		err = xa_dma_alloc(sc, &r->desc_mem, r->count * sizeof(struct xa_mg_desc));
	if (err != 0) {
		xa_mg_free_ring(r);
		return (err);
	}
	r->ctrl = r->ctrl_mem.vaddr;
	r->desc = r->desc_mem.vaddr;
	r->buf = malloc(r->count * sizeof(*r->buf), M_DEVBUF, M_WAITOK | M_ZERO);
	for (i = 0; i < r->count; i++) {
		err = xa_dma_alloc(sc, &r->buf[i], XA_MG_BUF_SIZE);
		if (err != 0) {
			xa_mg_free_ring(r);
			return (err);
		}
		r->desc[i].phys = r->buf[i].paddr;
		r->desc[i].virt = (uint64_t)(uintptr_t)r->buf[i].vaddr;
		r->desc[i].len = 0;
		r->desc[i].flags = 0;
	}
	/* The control structure last, once the descriptors and their buffers are complete. */
	r->ctrl->desc_virt = (uint64_t)(uintptr_t)r->desc;
	r->ctrl->desc_dma = r->desc_mem.paddr;
	r->ctrl->count = r->count;
	r->ctrl->mask = r->count - 1;
	r->ctrl->prod_idx = 0;
	r->ctrl->cons_idx = 0;
	r->ctrl->ready = 0;
	return (0);
}

/* Both addresses and both ready markers go in before the pattern word is cleared. */
static void
xa_mg_publish(struct xa_softc *sc)
{
	xa_mg_write(sc, XA_MG_RX_CTRL, (uint32_t)sc->mg_rx.ctrl_mem.paddr);
	xa_mg_write(sc, XA_MG_RX_CTRL + 4, (uint32_t)((uint64_t)sc->mg_rx.ctrl_mem.paddr >> 32));
	xa_mg_write(sc, XA_MG_TX_CTRL, (uint32_t)sc->mg_tx.ctrl_mem.paddr);
	xa_mg_write(sc, XA_MG_TX_CTRL + 4, (uint32_t)((uint64_t)sc->mg_tx.ctrl_mem.paddr >> 32));
	sc->mg_rx.ctrl->ready = XA_MG_READY_MAGIC;
	sc->mg_tx.ctrl->ready = XA_MG_READY_MAGIC;
	wmb();
	sc->mg_published = true;
	xa_mg_write(sc, XA_MG_PATTERN, 0);
}

/* 0x80 -> 0x82 is the host's step; 0x83 is the NPU's answer. */
static bool
xa_mg_link_poll(struct xa_softc *sc)
{
	uint32_t state;

	if (sc->mg_link_up)
		return (true);
	state = xa_mg_read(sc, XA_MG_ARM);
	if (state == XA_MG_ARM_VALUE) {
		xa_mg_write(sc, XA_MG_ARM, XA_MG_LINK_RINGS_READY);
		return (false);
	}
	if (state != XA_MG_LINK_UP)
		return (false);
	sc->mg_link_up = true;
	sc->mg_stage = 5;
	if_link_state_change(sc->mg_ifp, LINK_STATE_UP);
	device_printf(sc->dev, "mvmgmt: link up (target ack %#x on arm word)\n", state);
	return (true);
}

static void
xa_mg_poll(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;
	struct xa_mg_ring *r = &sc->mg_rx;
	struct xa_mg_ctrl *ctrl = r->ctrl;
	struct epoch_tracker et;
	struct mbuf *m;
	uint32_t cons, len;

	if (sc->stopping || !sc->mg_poll_on)
		return;
	/* tx reclaim: the NPU never writes tx cons back, so posted slots are released here */
	mtx_lock(&sc->mg_tx_lock);
	sc->mg_tx.local_cons = sc->mg_tx.ctrl->prod_idx;
	mtx_unlock(&sc->mg_tx_lock);

	if (xa_mg_link_poll(sc)) {
		CURVNET_SET_QUIET(vnet0);
		NET_EPOCH_ENTER(et);
		cons = ctrl->cons_idx;
		while (cons != ctrl->prod_idx) {
			struct xa_mg_desc *d = &r->desc[cons & ctrl->mask];

			len = d->len;
			if (len > 0 && len <= XA_MG_BUF_SIZE) {
				m = m_devget(r->buf[cons & ctrl->mask].vaddr, len, 0, sc->mg_ifp, NULL);
				if (m != NULL) {
					sc->mg_rx_pkts++;
					if_inc_counter(sc->mg_ifp, IFCOUNTER_IPACKETS, 1);
					if_inc_counter(sc->mg_ifp, IFCOUNTER_IBYTES, len);
					if_input(sc->mg_ifp, m);
				} else {
					sc->mg_rx_drop++;
					if_inc_counter(sc->mg_ifp, IFCOUNTER_IQDROPS, 1);
				}
			} else if (len != 0) {
				sc->mg_rx_drop++;
				if_inc_counter(sc->mg_ifp, IFCOUNTER_IERRORS, 1);
			}
			d->flags = (d->flags & ~XA_MG_DESC_OWN) | XA_MG_DESC_DONE;
			d->len = 0;
			cons = (cons + 1) & ctrl->mask;
			ctrl->cons_idx = cons;
		}
		NET_EPOCH_EXIT(et);
		CURVNET_RESTORE();
	}
	if (!sc->stopping && sc->mg_poll_on)
		taskqueue_enqueue_timeout(sc->tq, &sc->mg_poll_task,
		    MAX(1, XA_MG_POLL_MS * hz / 1000));
}

/* The first arm write; the poll task takes the link from there. */
static void
xa_mg_open(struct xa_softc *sc)
{
	if (sc->mg_poll_on)
		return;
	sc->mg_link_up = false;
	xa_mg_write(sc, XA_MG_ARM, XA_MG_ARM_VALUE);
	bus_write_1(sc->bar2, sc->mg_off + XA_MG_ACTIVE, XA_MG_ACTIVE_VALUE);
	sc->mg_poll_on = true;
	sc->mg_stage = 4;
	if_setdrvflagbits(sc->mg_ifp, IFF_DRV_RUNNING, IFF_DRV_OACTIVE);
	taskqueue_enqueue_timeout(sc->tq, &sc->mg_poll_task, 1);
}

static void
xa_mg_if_init(void *arg)
{
	struct xa_softc *sc = arg;

	if (sc->mg_published && !sc->stopping)
		xa_mg_open(sc);
}

static int
xa_mg_if_ioctl(if_t ifp, u_long cmd, caddr_t data)
{
	struct xa_softc *sc = if_getsoftc(ifp);
	struct ifreq *ifr = (struct ifreq *)data;

	switch (cmd) {
	case SIOCSIFMTU:
		if (ifr->ifr_mtu < ETHERMIN || ifr->ifr_mtu > XA_MG_MTU)
			return (EINVAL);
		if_setmtu(ifp, ifr->ifr_mtu);
		return (0);
	case SIOCSIFFLAGS:
		if ((if_getflags(ifp) & IFF_UP) != 0)
			xa_mg_if_init(sc);
		return (0);
	case SIOCADDMULTI:
	case SIOCDELMULTI:
		return (0);
	default:
		return (ether_ioctl(ifp, cmd, data));
	}
}

static int
xa_mg_if_transmit(if_t ifp, struct mbuf *m)
{
	struct xa_softc *sc = if_getsoftc(ifp);
	struct xa_mg_ring *r = &sc->mg_tx;
	struct xa_mg_ctrl *ctrl = r->ctrl;
	struct xa_mg_desc *d;
	uint32_t len = m->m_pkthdr.len, next, prod;

	if (!sc->mg_poll_on || ctrl == NULL || len > XA_MG_BUF_SIZE) {
		sc->mg_tx_drop++;
		if_inc_counter(ifp, IFCOUNTER_OERRORS, 1);
		m_freem(m);
		return (0);
	}
	mtx_lock(&sc->mg_tx_lock);
	prod = ctrl->prod_idx & ctrl->mask;
	next = (prod + 1) & ctrl->mask;
	if (next == r->local_cons) {
		mtx_unlock(&sc->mg_tx_lock);
		sc->mg_tx_drop++;
		if_inc_counter(ifp, IFCOUNTER_OQDROPS, 1);
		m_freem(m);
		return (0);
	}
	d = &r->desc[prod];
	m_copydata(m, 0, len, r->buf[prod].vaddr);
	d->len = len;
	d->flags = (d->flags & ~XA_MG_DESC_DONE) | XA_MG_DESC_OWN;
	wmb();
	ctrl->prod_idx = next;
	mtx_unlock(&sc->mg_tx_lock);
	sc->mg_tx_pkts++;
	if_inc_counter(ifp, IFCOUNTER_OPACKETS, 1);
	if_inc_counter(ifp, IFCOUNTER_OBYTES, len);
	ETHER_BPF_MTAP(ifp, m);
	m_freem(m);
	return (0);
}

static void
xa_mg_if_qflush(if_t ifp __unused)
{
}

/* Runs on the driver's thread: the pattern can take a long time to appear after power-on. */
static void xa_mg_init_run(struct xa_softc *sc);

static void
xa_mg_init(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;

	if (xa_mvmgmt != 0)
		xa_mg_init_run(sc);
	if (!sc->stopping)
		taskqueue_enqueue(sc->ctq, &sc->dp_init_task);
}

static void
xa_mg_init_run(struct xa_softc *sc)
{
	/* the control link's fixed host address, as the vendor host uses */
	static const uint8_t mac[ETHER_ADDR_LEN] = { 0x00, 0x00, 0x12, 0x13, 0x14, 0x15 };
	int err, waited = 0;

	sc->mg_off = sc->ctrl_off + XA_MG_WIN_OFFSET;
	sc->mg_stage = 1;
	while ((sc->mg_pattern = xa_mg_read(sc, XA_MG_PATTERN)) != XA_MG_PATTERN_WAIT) {
		if (sc->stopping)
			return;
		if (waited >= xa_mvmgmt_wait_s) {
			device_printf(sc->dev, "mvmgmt: pattern %#010x not seen after %d s "
			    "(word reads %#010x); giving up\n", XA_MG_PATTERN_WAIT, waited,
			    sc->mg_pattern);
			sc->mg_err = ETIMEDOUT;
			return;
		}
		if (waited % XA_MG_PATTERN_WARN_S == 0)
			device_printf(sc->dev, "mvmgmt: pattern %#010x not yet seen (word reads "
			    "%#010x), waiting\n", XA_MG_PATTERN_WAIT, sc->mg_pattern);
		pause("xamg", hz);
		waited++;
	}
	xa_mg_write(sc, XA_MG_PATTERN, XA_MG_PATTERN_ACK);
	sc->mg_stage = 2;
	device_printf(sc->dev, "mvmgmt: pattern detected, ack sent\n");

	err = xa_mg_alloc_ring(sc, &sc->mg_rx);
	if (err == 0)
		err = xa_mg_alloc_ring(sc, &sc->mg_tx);
	if (err != 0) {
		device_printf(sc->dev, "mvmgmt: ring allocation failed: %d\n", err);
		xa_mg_free_ring(&sc->mg_tx);
		xa_mg_free_ring(&sc->mg_rx);
		sc->mg_err = err;
		return;
	}
	device_printf(sc->dev, "mvmgmt: rx/tx rings allocated (%u x %zu B descriptors, %u B "
	    "buffers)\n", XA_MG_RING_CNT, sizeof(struct xa_mg_desc), XA_MG_BUF_SIZE);

	CURVNET_SET_QUIET(vnet0);
	sc->mg_ifp = if_alloc(IFT_ETHER);
	if_setsoftc(sc->mg_ifp, sc);
	if_initname(sc->mg_ifp, "mvmgmt", 0);
	if_setflags(sc->mg_ifp, IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST);
	if_setinitfn(sc->mg_ifp, xa_mg_if_init);
	if_setioctlfn(sc->mg_ifp, xa_mg_if_ioctl);
	if_settransmitfn(sc->mg_ifp, xa_mg_if_transmit);
	if_setqflushfn(sc->mg_ifp, xa_mg_if_qflush);
	if_setcapabilities(sc->mg_ifp, IFCAP_LINKSTATE | IFCAP_JUMBO_MTU);
	if_setcapenable(sc->mg_ifp, IFCAP_LINKSTATE | IFCAP_JUMBO_MTU);
	ether_ifattach(sc->mg_ifp, mac);
	if_setmtu(sc->mg_ifp, XA_MG_MTU);
	if_link_state_change(sc->mg_ifp, LINK_STATE_DOWN);
	CURVNET_RESTORE();

	xa_mg_publish(sc);
	sc->mg_stage = 3;
	device_printf(sc->dev, "mvmgmt: ring addresses published, pattern word cleared; "
	    "mvmgmt0 created\n");
	xa_mg_open(sc);
}

static void
xa_hold_noop(void *arg __unused)
{
}

/*
 * pfSense assigns its interfaces early in the start-up and stops to ask if one is missing. The
 * ports appear only when the NPU's port agent answers, a minute or more after power-on, so the
 * boot is held until then.
 */
static void
xa_hold_release(struct xa_softc *sc, const char *why)
{
	bool was;

	mtx_lock(&sc->lock);
	was = sc->hook_on;
	sc->hook_on = false;
	mtx_unlock(&sc->lock);
	if (was) {
		config_intrhook_disestablish(&sc->hook);
		device_printf(sc->dev, "boot hold released after %d s: %s\n",
		    (int)(ticks - sc->hook_start) / hz, why);
	}
}

static void
xa_sleep_ms(int ms)
{
	pause("xgsarm", MAX(1, ms * hz / 1000));
}

static void
xa_dp_fail(struct xa_softc *sc, int err, const char *what)
{
	sc->dp_err = err;
	strlcpy(sc->dp_what, what, sizeof(sc->dp_what));
	device_printf(sc->dev, "data path: %s failed: %d\n", what, err);
	xa_hold_release(sc, "data path failed");
}

static uint32_t
xa_giu_read(struct xa_softc *sc, bus_size_t off)
{
	return (bus_read_4(sc->bar0, off));
}

static void
xa_giu_write(struct xa_softc *sc, bus_size_t off, uint32_t v)
{
	bus_write_4(sc->bar0, off, v);
}

/* index word n of the giu window: the words start at dev_use_size */
static uint32_t
xa_idx_read(struct xa_softc *sc, uint32_t n)
{
	return (bus_read_4(sc->bar0, sc->dus + 4 * n));
}

static void
xa_idx_write(struct xa_softc *sc, uint32_t n, uint32_t v)
{
	bus_write_4(sc->bar0, sc->dus + 4 * n, v);
}

/* First-VF BAR base masked to the PF BAR size; the target reads it back from the giu window. */
static int
xa_vf_bar_off(struct xa_softc *sc, int bar, uint64_t size, uint64_t *off)
{
	uint32_t lo, hi = 0;
	int pos, where;

	if (pci_find_extcap(sc->dev, PCIZ_SRIOV, &pos) != 0)
		return (ENODEV);
	where = pos + PCIR_SRIOV_BAR(0) + bar * 4;
	lo = pci_read_config(sc->dev, where, 4);
	if ((lo & PCIM_BAR_MEM_TYPE) == PCIM_BAR_MEM_64)
		hi = pci_read_config(sc->dev, where + 4, 4);
	lo &= PCIM_BAR_MEM_BASE;
	*off = (size - 1) & (((uint64_t)hi << 32) | lo);
	return (0);
}

/*
 * giu bring-up: wait for DEV_READY, publish the command and notification rings, raise
 * HOST_MGMT_READY, wait for DEV_MGMT_READY.
 */
static int
xa_giu_init(struct xa_softc *sc)
{
	uint64_t vf0 = 0, vf2 = 0;
	uint32_t status = 0;
	int err, i;

	for (i = 0; i < 2000; i++) {
		status = xa_giu_read(sc, XA_GIU_STATUS);
		if ((status & XA_GIU_ST_DEV_READY) != 0)
			break;
		if (sc->stopping)
			return (EINTR);
		if (i % 200 == 0)
			device_printf(sc->dev, "giu facility not ready yet: status=%#010x\n", status);
		xa_sleep_ms(10);
	}
	if ((status & XA_GIU_ST_DEV_READY) == 0)
		return (ETIMEDOUT);
	device_printf(sc->dev, "giu facility dev-ready, status=%#010x\n", status);

	sc->dus = xa_giu_read(sc, XA_GIU_DEV_USE_SIZE);
	if (sc->dus + 16 > XA_GIU_WIN_SIZE) {
		device_printf(sc->dev, "giu: dev_use_size %#x leaves no room for indices\n", sc->dus);
		return (EINVAL);
	}
	if (xa_vf_bar_off(sc, 0, 0x100000, &vf0) == 0 && xa_vf_bar_off(sc, 2, 0x1000000, &vf2) == 0) {
		bus_write_8(sc->bar0, XA_GIU_VF_BAR0_OFF, vf0);
		bus_write_8(sc->bar0, XA_GIU_VF_BAR2_OFF, vf2);
		device_printf(sc->dev, "giu: VF BAR offsets bar0=%#jx bar2=%#jx written\n",
		    (uintmax_t)vf0, (uintmax_t)vf2);
	} else
		device_printf(sc->dev, "giu: SR-IOV VF BAR offsets unavailable\n");

	err = xa_dma_alloc(sc, &sc->giu_cmd, XA_GIU_RING_LEN * XA_GIU_DESC_SIZE);
	if (err == 0)
		err = xa_dma_alloc(sc, &sc->giu_notif, XA_GIU_RING_LEN * XA_GIU_DESC_SIZE);
	if (err != 0)
		return (err);

	/* four index words on the device's own BAR: cmd prod, cmd cons, notif prod, notif cons */
	for (i = 0; i < 4; i++)
		xa_idx_write(sc, i, 0);
	sc->giu_published = true;
	bus_write_8(sc->bar0, XA_GIU_CMD_Q_ADDR, sc->giu_cmd.paddr);
	xa_giu_write(sc, XA_GIU_CMD_Q_PROD, sc->dus + 0);
	xa_giu_write(sc, XA_GIU_CMD_Q_CONS, sc->dus + 4);
	xa_giu_write(sc, XA_GIU_CMD_Q_LEN, XA_GIU_RING_LEN);
	bus_write_8(sc->bar0, XA_GIU_NOTIF_Q_ADDR, sc->giu_notif.paddr);
	xa_giu_write(sc, XA_GIU_NOTIF_Q_PROD, sc->dus + 8);
	xa_giu_write(sc, XA_GIU_NOTIF_Q_CONS, sc->dus + 12);
	xa_giu_write(sc, XA_GIU_NOTIF_Q_LEN, XA_GIU_RING_LEN);
	wmb();
	xa_giu_write(sc, XA_GIU_STATUS, status | XA_GIU_ST_HOST_MGMT_READY);

	for (i = 0; i < 2000; i++) {
		status = xa_giu_read(sc, XA_GIU_STATUS);
		if ((status & XA_GIU_ST_DEV_MGMT_READY) != 0)
			break;
		xa_sleep_ms(1);
	}
	if ((status & XA_GIU_ST_DEV_MGMT_READY) == 0) {
		device_printf(sc->dev, "giu: timed out waiting for DEV_MGMT_READY (status=%#010x)\n",
		    status);
		return (ETIMEDOUT);
	}
	sc->giu_ready = true;
	device_printf(sc->dev, "giu facility mgmt rings up, status=%#010x\n", status);
	return (0);
}

/*
 * Pop one notification message, which may span descriptors: 56 B from each until a SINGLE or
 * LAST position, then the consumer index is written. Returns the descriptor count, 0 if empty.
 */
static int
xa_notif_pop(struct xa_softc *sc, uint8_t *buf, uint16_t *idx, uint8_t *code)
{
	uint32_t np = xa_idx_read(sc, 2) % XA_GIU_RING_LEN;
	uint32_t nc = xa_idx_read(sc, 3) % XA_GIU_RING_LEN;
	int n = 0, pos;

	sx_assert(&sc->mgmt_lock, SA_XLOCKED);
	if (np == nc)
		return (0);
	rmb();
	do {
		struct xa_cmd_desc *d = (struct xa_cmd_desc *)((uint8_t *)sc->giu_notif.vaddr +
		    nc * XA_GIU_DESC_SIZE);

		if (n == 0) {
			*idx = le16toh(d->cmd_idx);
			*code = d->cmd_code;
		}
		pos = XA_BUF_POS(d->flags);
		if (n < (int)(XA_MGMT_RESP_LEN / XA_MGMT_DATA_LEN))
			memcpy(buf + n * XA_MGMT_DATA_LEN, d->data, XA_MGMT_DATA_LEN);
		n++;
		nc = (nc + 1) % XA_GIU_RING_LEN;
		if (pos == XA_BUF_POS_FIRST_MID && xa_idx_read(sc, 2) % XA_GIU_RING_LEN == nc)
			break;		/* truncated message */
	} while (pos != XA_BUF_POS_SINGLE && pos != XA_BUF_POS_LAST);
	xa_idx_write(sc, 3, nc);
	return (n);
}

static void
xa_notif_handle(struct xa_softc *sc, const uint8_t *buf, uint16_t idx, uint8_t code)
{
	if (idx == XA_CMD_ID_NOTIFICATION && code == XA_NC_PF_LINK_CHANGE) {
		uint32_t st = le32dec(buf);

		device_printf(sc->dev, "mgmt: notif LINK_CHANGE link_status=%u\n", st);
		if (st != 0 && !sc->giu_link_up) {
			sc->giu_link_ticks = ticks;
			sc->giu_link_nudge = true;
		}
		sc->giu_link_up = st != 0;
	} else if (idx == XA_CMD_ID_NOTIFICATION && code == XA_NC_PF_KEEP_ALIVE) {
		if (sc->ka_count++ == 0)
			device_printf(sc->dev, "mgmt: notif KEEP_ALIVE (first)\n");
	} else
		device_printf(sc->dev, "mgmt: notif idx=%#x code=%u data0=%#04x (dropped)\n", idx,
		    code, buf[0]);
}

static void
xa_notif_drain(struct xa_softc *sc)
{
	uint8_t buf[XA_MGMT_RESP_LEN];
	uint16_t idx;
	uint8_t code;

	sx_xlock(&sc->mgmt_lock);
	while (xa_notif_pop(sc, buf, &idx, &code) > 0)
		xa_notif_handle(sc, buf, idx, code);
	sx_xunlock(&sc->mgmt_lock);
}

/* One management command; resp[0] is the NPU's status. Sleeps: control thread only. */
static int
xa_mgmt_cmd(struct xa_softc *sc, uint8_t code, const void *req, unsigned int req_len,
    bool noresp, uint8_t *resp)
{
	struct xa_cmd_desc *d;
	uint8_t buf[XA_MGMT_RESP_LEN];
	uint32_t prod, cons;
	uint16_t idx, nidx;
	uint8_t ncode;
	int err = ETIMEDOUT, t;

	if (req_len > XA_MGMT_DATA_LEN)
		return (EINVAL);
	memset(resp, 0, XA_MGMT_RESP_LEN);
	sx_xlock(&sc->mgmt_lock);
	idx = ++sc->mgmt_idx;
	if (idx == 0 || idx == XA_CMD_ID_NOTIFICATION)
		idx = sc->mgmt_idx = 1;
	prod = xa_idx_read(sc, 0);
	cons = xa_idx_read(sc, 1);
	if ((prod + 1) % XA_GIU_RING_LEN == cons % XA_GIU_RING_LEN) {
		sx_xunlock(&sc->mgmt_lock);
		return (EBUSY);
	}
	d = (struct xa_cmd_desc *)((uint8_t *)sc->giu_cmd.vaddr +
	    (prod % XA_GIU_RING_LEN) * XA_GIU_DESC_SIZE);
	memset(d, 0, sizeof(*d));
	d->cmd_idx = htole16(idx);
	d->app_code = htole16(XA_AC_PF_MANAGER);
	d->cmd_code = code;
	d->client_id = 0;
	d->client_type = XA_CDT_PF;
	if (noresp)
		d->flags |= XA_CMD_FLAG_NO_RESP;
	if (req != NULL)
		memcpy(d->data, req, req_len);
	wmb();
	xa_idx_write(sc, 0, (prod + 1) % XA_GIU_RING_LEN);
	if (noresp) {
		sx_xunlock(&sc->mgmt_lock);
		return (0);
	}
	for (t = 0; t < XA_MGMT_TIMEOUT_MS; t++) {
		if (xa_notif_pop(sc, buf, &nidx, &ncode) > 0) {
			if (nidx == idx) {
				memcpy(resp, buf, sizeof(buf));
				err = resp[0] != 0 ? EIO : 0;
				break;
			}
			xa_notif_handle(sc, buf, nidx, ncode);
			continue;
		}
		xa_sleep_ms(1);
	}
	sx_xunlock(&sc->mgmt_lock);
	return (err);
}

static int
xa_dq_cmd(struct xa_softc *sc, const char *name, uint8_t code, const void *req,
    unsigned int len, uint8_t *resp)
{
	int err = xa_mgmt_cmd(sc, code, req, len, false, resp);

	device_printf(sc->dev, "mgmt: %s ret=%d status=%#04x\n", name, err, resp[0]);
	return (err);
}

static void
xa_dq_free(struct xa_softc *sc)
{
	uint32_t i, q;

	for (q = 0; q < XA_DQ_MAXRXQ; q++) {
		struct xa_rxq *rq = &sc->dq_q[q];

		if (rq->buf != NULL) {
			for (i = 0; i < XA_DQ_BP_FILL; i++) {
				if (rq->buf[i].paddr != 0)
					bus_dmamap_unload(sc->rxbuf_tag, rq->buf[i].map);
				if (rq->buf[i].vaddr != NULL)
					bus_dmamem_free(sc->rxbuf_tag, rq->buf[i].vaddr, rq->buf[i].map);
			}
			free(rq->buf, M_DEVBUF);
			rq->buf = NULL;
		}
		xa_dma_free(&rq->rx);
		xa_dma_free(&rq->bp);
	}
	if (sc->rxbuf_tag != NULL) {
		bus_dma_tag_destroy(sc->rxbuf_tag);
		sc->rxbuf_tag = NULL;
	}
	xa_dma_free(&sc->dq_txs);
	xa_dma_free(&sc->dq_tx);
	for (q = 1; q < XA_DQ_MAXRXQ; q++)
		xa_dma_free(&sc->dq_txx[q]);
}

/* A frame from the data queues is [be16 tag][64 B metadata][frame]: hand it to its port. */
/* Addresses, ports and TCP flags of an untagged, unfragmented IPv4 TCP or UDP frame. */
static bool
xa_fp_parse(const uint8_t *eth, uint32_t len, struct xa_fp_tuple *t, uint8_t *tcpfl)
{
	const uint8_t *ip = eth + ETHER_HDR_LEN, *l4;
	uint32_t ihl;

	*tcpfl = 0;
	if (len < ETHER_HDR_LEN + 20 + 4 || be16dec(eth + 12) != ETHERTYPE_IP || (ip[0] >> 4) != 4)
		return (false);
	ihl = (ip[0] & 0xf) * 4U;
	if (ihl < 20 || (be16dec(ip + 6) & 0x3fff) != 0 ||
	    (ip[9] != IPPROTO_TCP && ip[9] != IPPROTO_UDP) || len < ETHER_HDR_LEN + ihl + 4)
		return (false);
	l4 = ip + ihl;
	memset(t, 0, sizeof(*t));
	memcpy(&t->saddr, ip + 12, 4);
	memcpy(&t->daddr, ip + 16, 4);
	memcpy(&t->sport, l4, 2);
	memcpy(&t->dport, l4 + 2, 2);
	t->proto = ip[9];
	if (t->proto == IPPROTO_TCP) {
		if (len < ETHER_HDR_LEN + ihl + 14)
			return (false);
		*tcpfl = l4[13];
	}
	return (true);
}

static bool
xa_fp_same(const struct xa_fp_tuple *a, const struct xa_fp_tuple *b)
{
	return (a->saddr == b->saddr && a->daddr == b->daddr && a->sport == b->sport &&
	    a->dport == b->dport && a->proto == b->proto);
}

/* b is a's answer: source and destination swapped */
static bool
xa_fp_reply(const struct xa_fp_tuple *a, const struct xa_fp_tuple *b)
{
	return (a->saddr == b->daddr && a->daddr == b->saddr && a->sport == b->dport &&
	    a->dport == b->sport && a->proto == b->proto);
}

static uint32_t
xa_fp_ws_hash(const struct xa_fp_tuple *t)
{
	uint32_t h = t->saddr ^ (t->daddr * 2654435761U) ^ ((uint32_t)t->sport << 16) ^ t->dport;

	return ((h ^ (h >> 16) ^ (h >> 8)) & (XA_FP_WS_SZ - 1));
}

/* The window scale option of a TCP SYN; 0 when the SYN offers none. eth was checked by xa_fp_parse(). */
static uint8_t
xa_fp_syn_wscale(const uint8_t *eth, uint32_t len)
{
	const uint8_t *ip = eth + ETHER_HDR_LEN, *l4, *o, *end;
	uint32_t doff;

	l4 = ip + (ip[0] & 0xf) * 4U;
	if (l4 + 20 > eth + len)
		return (0);
	doff = (l4[12] >> 4) * 4U;
	end = l4 + doff;
	if (doff < 20 || end > eth + len)
		return (0);
	for (o = l4 + 20; o < end;) {
		if (o[0] == 0)
			break;
		if (o[0] == 1) {
			o++;
			continue;
		}
		if (o + 1 >= end || o[1] < 2 || o + o[1] > end)
			break;
		if (o[0] == 3 && o[1] == 3)
			return (MIN(o[2], 14));
		o += o[1];
	}
	return (0);
}

/*
 * A forwarded frame on its way out: eth is the frame as sent, ft what it was received as.
 * Returns the flow id to put in the tx metadata. Once both directions of a connection have
 * been seen, each direction is queued for programming; FIN and RST end the offload.
 */
static uint32_t
xa_fp_tx(struct xa_softc *sc, struct xa_port *p, const uint8_t *eth, uint32_t len,
    const struct xa_fp_tag *ft)
{
	struct xa_fp_slot *s = NULL, *fr = NULL, *lru = NULL, *half = NULL;
	struct xa_fp_dir *d;
	struct xa_fp_tuple out;
	uint32_t i, used = 0, dir = 0;
	uint8_t tfl;
	bool end, kick = false;

	if (ft->lif == p->lif || !xa_fp_parse(eth, len, &out, &tfl) || out.proto != ft->t.proto)
		return (0);
	end = (tfl & 0x07) != 0;	/* FIN, SYN, RST */
	mtx_lock(&sc->fp_lock);
	for (i = 0; i < XA_FP_SLOTS; i++) {
		struct xa_fp_slot *c = &sc->fp_slot[i];

		if (!c->used) {
			if (fr == NULL)
				fr = c;
			continue;
		}
		if (c->created && !c->dead) {
			used++;
			if (lru == NULL || (int)(c->t_seen - lru->t_seen) < 0)
				lru = c;
		} else if (!c->created && !c->dead && (!c->have[0] || !c->have[1]) &&
		    (half == NULL || (int)(c->t_seen - half->t_seen) < 0))
			half = c;
		if (s != NULL)
			continue;
		if (xa_fp_same(&c->in[0], &ft->t)) {
			s = c;
			dir = 0;
		} else if (xa_fp_reply(&c->out[0], &ft->t)) {
			s = c;
			dir = 1;
		}
	}
	if (s != NULL && end) {
		if (!s->dead) {
			s->dead = true;
			kick = true;
		}
		goto out;
	}
	if (end || (s != NULL && s->dead))
		goto out;
	if (s == NULL) {
		/* no free slot: the oldest connection seen in one direction only gives way */
		if (fr == NULL && half != NULL && (u_int)(ticks - half->t_seen) > (u_int)hz)
			fr = half;
		if (fr == NULL || xa_fp_max_flows <= 0)
			goto out;
		s = fr;
		i = s->rev;
		memset(s, 0, sizeof(*s));
		s->rev = i;
		s->used = true;
		dir = 0;
	}
	if (!s->have[dir]) {
		const struct xa_fp_ws *w = &sc->fp_ws[xa_fp_ws_hash(&ft->t)];

		s->in[dir] = ft->t;
		s->out[dir] = out;
		s->have[dir] = true;
		if (w->valid && xa_fp_same(&w->t, &ft->t)) {
			s->ws[dir] = w->ws;
			s->ws_ok[dir] = true;
		}
	}
	s->t_seen = ticks;
	if (!s->have[0] || !s->have[1])
		goto out;
	/* TCP is handed over only with both window scales known: its SYNs were seen */
	if (out.proto == IPPROTO_TCP && (!s->ws_ok[0] || !s->ws_ok[1])) {
		if (!s->created)
			sc->fp_no_ws++;
		goto out;
	}
	if (!s->created && used >= (uint32_t)MIN(xa_fp_max_flows, XA_FP_MAX_FLOWS)) {
		/* full: the connection the host has seen least recently is taken back first */
		if (lru != NULL && (u_int)(ticks - lru->t_seen) > (u_int)XA_FP_HALF_S * (u_int)hz) {
			lru->dead = true;
			kick = true;
		}
		goto out;
	}
	d = &s->d[dir];
	if (d->prog == ft->ident && d->lif == p->lif && memcmp(d->dmac, eth, ETHER_ADDR_LEN) == 0 &&
	    memcmp(d->smac, eth + ETHER_ADDR_LEN, ETHER_ADDR_LEN) == 0)
		goto out;
	/* the NPU ignores a second program of one direction for some milliseconds */
	if (d->prog != 0 && (u_int)(ticks - d->t_prog) < (u_int)MAX(1, hz / 50))
		goto out;
	d->want = ft->ident;
	d->lif = p->lif;
	d->mtu = (uint16_t)if_getmtu(p->ifp);
	memcpy(d->dmac, eth, ETHER_ADDR_LEN);
	memcpy(d->smac, eth + ETHER_ADDR_LEN, ETHER_ADDR_LEN);
	if (!d->pending) {
		d->pending = true;
		kick = true;
	}
out:
	mtx_unlock(&sc->fp_lock);
	if (kick)
		taskqueue_enqueue_timeout(sc->ctq, &sc->fp_task, 0);
	return (ft->ident);
}

static void
xa_port_rx(struct xa_softc *sc, const uint8_t *pkt, uint32_t len)
{
	struct xa_port *p = NULL;
	struct xa_fp_tag *ft;
	struct xa_fp_tuple tp;
	struct mbuf *m;
	uint32_t i, ident = 0;
	uint16_t tag;
	uint8_t tfl;

	if (len < XA_PPORT_TAGLEN + ETHER_HDR_LEN)
		return;
	tag = be16dec(pkt);
	/* with offload on the NPU names, in the metadata, the flow a frame belongs to */
	if (le32dec(pkt + XA_PPORT_HLEN) == XA_META_FP2SP_MAGIC) {
		sc->fp_rx_meta++;
		if ((pkt[XA_PPORT_HLEN + 5] & XA_META_FP2SP_FLOW_VALID) != 0) {
			sc->fp_rx_last_flow = ident = le32dec(pkt + XA_PPORT_HLEN + 8);
			if (sc->fp_rx_flow++ < 16)
				device_printf(sc->dev, "fp: rx tag=0x%x mflow id=%u rev=%u valid=%u "
				    "md_valid=0x%02x\n", tag, sc->fp_rx_last_flow & 0x1ffffff,
				    (sc->fp_rx_last_flow >> 25) & 0x3f, sc->fp_rx_last_flow >> 31,
				    pkt[XA_PPORT_HLEN + 5]);
		}
	}
	for (i = 0; i < sc->nports; i++)
		if (sc->port[i].tag == tag) {
			p = &sc->port[i];
			break;
		}
	if (p == NULL && tag == XA_FP_TAG_NPU) {
		sc->fp_npu_frames++;
		return;
	}
	if (p == NULL) {
		if (sc->rx_notag++ < 8)
			device_printf(sc->dev, "rx: no port has tag=0x%x len=%u: %40D\n", tag, len,
			    pkt, " ");
		return;
	}
	if (!p->hw_open || (if_getflags(p->ifp) & IFF_UP) == 0) {
		sc->rx_down++;
		return;
	}
	len -= XA_PPORT_TAGLEN;
	m = m_devget(__DECONST(char *, pkt + XA_PPORT_TAGLEN), len, ETHER_ALIGN, p->ifp, NULL);
	if (m == NULL) {
		if_inc_counter(p->ifp, IFCOUNTER_IQDROPS, 1);
		return;
	}
	if (sc->fp_active && xa_fp_max_flows > 0 &&
	    xa_fp_parse(pkt + XA_PPORT_TAGLEN, len, &tp, &tfl) && (tfl & 0x02) != 0) {
		struct xa_fp_ws *w = &sc->fp_ws[xa_fp_ws_hash(&tp)];

		mtx_lock(&sc->fp_lock);
		w->t = tp;
		w->ws = xa_fp_syn_wscale(pkt + XA_PPORT_TAGLEN, len);
		w->valid = true;
		mtx_unlock(&sc->fp_lock);
	}
	if (ident != 0 && sc->fp_active && xa_fp_max_flows > 0 &&
	    xa_fp_parse(pkt + XA_PPORT_TAGLEN, len, &tp, &tfl)) {
		ft = (struct xa_fp_tag *)m_tag_alloc(XA_FP_MTAG_COOKIE, XA_FP_MTAG_FLOW,
		    sizeof(*ft) - sizeof(ft->tag), M_NOWAIT);
		if (ft != NULL) {
			ft->ident = ident;
			ft->t = tp;
			ft->lif = p->lif;
			m_tag_prepend(m, &ft->tag);
			sc->fp_tagged++;
		}
	}
	sc->rx_total++;
	if_inc_counter(p->ifp, IFCOUNTER_IPACKETS, 1);
	if_inc_counter(p->ifp, IFCOUNTER_IBYTES, len);
	if_input(p->ifp, m);
}

/* Consume rx descriptors and hand each buffer back to the buffer pool. */
static uint32_t
xa_dq_rx(struct xa_softc *sc, struct xa_rxq *rq)
{
	struct xa_bp_desc *bp = rq->bp.vaddr;
	uint32_t prod = xa_idx_read(sc, rq->idx_rx) % XA_DQ_RING_LEN;
	uint32_t n = 0;

	while (rq->rx_cons != prod && n < XA_DQ_RX_BUDGET) {
		uint8_t *d = (uint8_t *)rq->rx.vaddr + rq->rx_cons * XA_DQ_RXTX_DESC;
		uint64_t cookie = le64dec(d + XA_DESC_COOKIE);
		uint16_t len = le16dec(d + XA_DESC_BYTE_CNT);

		if (cookie >= 1 && cookie < XA_DQ_RING_LEN && rq->buf[cookie - 1].vaddr != NULL) {
			uint32_t i = cookie - 1;

			if ((uint32_t)XA_DQ_PKT_PAD + d[XA_DESC_PKT_OFFSET] + len <=
			    sc->dq_buf_sz + XA_DQ_PKT_PAD)
				xa_port_rx(sc, (uint8_t *)rq->buf[i].vaddr + XA_DQ_PKT_PAD +
				    d[XA_DESC_PKT_OFFSET], len);
			bp[rq->bp_prod].buff_addr_phys = htole64(rq->buf[i].paddr + XA_DQ_PKT_PAD);
			bp[rq->bp_prod].buff_cookie = htole64(cookie);
			rq->bp_prod = (rq->bp_prod + 1) % XA_DQ_RING_LEN;
		} else
			sc->rx_badcookie++;
		rq->rx_pkts++;
		rq->rx_cons = (rq->rx_cons + 1) % XA_DQ_RING_LEN;
		n++;
	}
	if (n != 0) {
		wmb();
		xa_idx_write(sc, rq->idx_bp, rq->bp_prod);
		xa_idx_write(sc, rq->idx_rx + 1, rq->rx_cons);
	}
	return (n);
}

static int
xa_dq_setup(struct xa_softc *sc)
{
	uint8_t resp[XA_MGMT_RESP_LEN], req[XA_MGMT_DATA_LEN];
	static const uint8_t pf_mac[ETHER_ADDR_LEN] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05 };
	struct xa_bp_desc *bp;
	uint32_t i, q, nq, idx;
	int err;

	nq = MIN(MAX(xa_rx_queues, 1), (int)XA_DQ_MAXRXQ);
	if (sc->dq_buf_sz == 0 || sc->dus + 4 * (10 + 6 * (nq - 1)) > XA_GIU_WIN_SIZE)
		return (EINVAL);
	sc->dq_nq = nq;
	err = bus_dma_tag_create(bus_get_dma_tag(sc->dev), PAGE_SIZE, 0, XA_DMA_MAXADDR,
	    BUS_SPACE_MAXADDR, NULL, NULL, sc->dq_buf_sz + XA_DQ_PKT_PAD, 1,
	    sc->dq_buf_sz + XA_DQ_PKT_PAD, 0, NULL, NULL, &sc->rxbuf_tag);
	if (err != 0)
		return (err);
	for (q = 0; q < nq; q++) {
		struct xa_rxq *rq = &sc->dq_q[q];

		rq->idx_rx = q != 0 ? 10 + 4 * (q - 1) : XA_DQ_IDX_RX_PROD;
		rq->idx_bp = q != 0 ? 12 + 4 * (q - 1) : XA_DQ_IDX_BP_PROD;
		err = xa_dma_alloc(sc, &rq->rx, XA_DQ_RING_LEN * XA_DQ_RXTX_DESC);
		if (err == 0)
			err = xa_dma_alloc(sc, &rq->bp, XA_DQ_RING_LEN * XA_DQ_BP_DESC);
		if (err != 0)
			return (err);
	}
	err = xa_dma_alloc(sc, &sc->dq_tx, XA_DQ_RING_LEN * XA_DQ_RXTX_DESC);
	for (q = 1; err == 0 && q < nq; q++)
		err = xa_dma_alloc(sc, &sc->dq_txx[q], XA_DQ_RING_LEN * XA_DQ_RXTX_DESC);
	if (err == 0)
		err = xa_dma_alloc(sc, &sc->dq_txs, XA_DQ_TXSLOTS * XA_DQ_TXSLOT_SZ);
	if (err != 0)
		return (err);
	for (i = 4; i < 10 + 6 * (nq - 1); i++)
		xa_idx_write(sc, i, 0);

	/* CC_PF_INIT: one TC each way, mtu and mru = PF MTU + header + FCS */
	memset(req, 0, sizeof(req));
	le32enc(req + 0, 1);
	le32enc(req + 4, 1);
	le16enc(req + 8, XA_PF_MTU + 18);
	le16enc(req + 10, XA_PF_MTU + 18);
	req[12] = 1;
	if ((err = xa_dq_cmd(sc, "CC_PF_INIT", XA_CC_PF_INIT, req, 13, resp)) != 0)
		return (err);

	/* CC_PF_INGRESS_TC_ADD: tc 0, nq queues, 2-tuple hash when there is more than one */
	memset(req, 0, sizeof(req));
	le32enc(req + 4, nq);
	req[12] = nq > 1 ? 1 : 0;
	if ((err = xa_dq_cmd(sc, "CC_PF_INGRESS_TC_ADD", XA_CC_PF_INGRESS_TC_ADD, req, 13,
	    resp)) != 0)
		return (err);

	/* CC_PF_INGRESS_DATA_Q_ADD: an rx ring and a buffer-pool ring for each queue */
	for (q = 0; q < nq; q++) {
		struct xa_rxq *rq = &sc->dq_q[q];

		memset(req, 0, sizeof(req));
		le64enc(req + 0, rq->rx.paddr);
		le32enc(req + 8, sc->dus + 4 * rq->idx_rx);
		le32enc(req + 12, sc->dus + 4 * (rq->idx_rx + 1));
		le64enc(req + 16, rq->bp.paddr);
		le32enc(req + 24, sc->dus + 4 * rq->idx_bp);
		le32enc(req + 28, sc->dus + 4 * (rq->idx_bp + 1));
		le32enc(req + 32, XA_DQ_RING_LEN);
		le32enc(req + 36, 0);		/* msix_id: none, the rings are polled */
		le32enc(req + 40, 0);		/* tc */
		le32enc(req + 44, sc->dq_buf_sz);
		if ((err = xa_dq_cmd(sc, "CC_PF_INGRESS_DATA_Q_ADD", XA_CC_PF_INGRESS_DATA_Q_ADD,
		    req, 48, resp)) != 0)
			return (err);
	}

	memset(req, 0, sizeof(req));
	le32enc(req + 4, nq);
	le32enc(req + 8, nq);
	if ((err = xa_dq_cmd(sc, "CC_PF_EGRESS_TC_ADD", XA_CC_PF_EGRESS_TC_ADD, req, 12,
	    resp)) != 0)
		return (err);

	/* CC_PF_EGRESS_DATA_Q_ADD: the tx ring the host sends on, then the registered-only ones */
	memset(req, 0, sizeof(req));
	le64enc(req + 0, sc->dq_tx.paddr);
	le32enc(req + 8, sc->dus + 4 * XA_DQ_IDX_TX_PROD);
	le32enc(req + 12, sc->dus + 4 * (XA_DQ_IDX_TX_PROD + 1));
	le32enc(req + 16, XA_DQ_RING_LEN);
	if ((err = xa_dq_cmd(sc, "CC_PF_EGRESS_DATA_Q_ADD", XA_CC_PF_EGRESS_DATA_Q_ADD, req, 32,
	    resp)) != 0)
		return (err);
	for (q = 1; q < nq; q++) {
		idx = 10 + 4 * (nq - 1) + 2 * (q - 1);
		memset(req, 0, sizeof(req));
		le64enc(req + 0, sc->dq_txx[q].paddr);
		le32enc(req + 8, sc->dus + 4 * idx);
		le32enc(req + 12, sc->dus + 4 * (idx + 1));
		le32enc(req + 16, XA_DQ_RING_LEN);
		if ((err = xa_dq_cmd(sc, "CC_PF_EGRESS_DATA_Q_ADD", XA_CC_PF_EGRESS_DATA_Q_ADD,
		    req, 32, resp)) != 0)
			return (err);
	}
	if ((err = xa_dq_cmd(sc, "CC_PF_INIT_DONE", XA_CC_PF_INIT_DONE, NULL, 0, resp)) != 0)
		return (err);
	device_printf(sc->dev, "mgmt: queues configured (%u rx queue(s); rx/tx/bp %u entries "
	    "each)\n", nq, XA_DQ_RING_LEN);
	sc->dp_stage = 3;

	le32enc(req, XA_PF_MTU);
	(void)xa_dq_cmd(sc, "CC_PF_MTU", XA_CC_PF_MTU, req, 4, resp);
	memcpy(req, pf_mac, ETHER_ADDR_LEN);
	(void)xa_dq_cmd(sc, "CC_PF_MAC_ADDR", XA_CC_PF_MAC_ADDR, req, ETHER_ADDR_LEN, resp);

	/* Fill each buffer pool after INIT_DONE. */
	for (q = 0; q < nq; q++) {
		struct xa_rxq *rq = &sc->dq_q[q];

		rq->buf = malloc(XA_DQ_RING_LEN * sizeof(*rq->buf), M_DEVBUF, M_WAITOK | M_ZERO);
		bp = rq->bp.vaddr;
		for (i = 0; i < XA_DQ_BP_FILL; i++) {
			err = bus_dmamem_alloc(sc->rxbuf_tag, &rq->buf[i].vaddr,
			    BUS_DMA_WAITOK | BUS_DMA_COHERENT, &rq->buf[i].map);
			if (err != 0) {
				rq->buf[i].vaddr = NULL;
				return (err);
			}
			err = bus_dmamap_load(sc->rxbuf_tag, rq->buf[i].map, rq->buf[i].vaddr,
			    sc->dq_buf_sz + XA_DQ_PKT_PAD, xa_dma_cb, &rq->buf[i].paddr,
			    BUS_DMA_NOWAIT);
			if (err != 0 || rq->buf[i].paddr == 0)
				return (err != 0 ? err : ENOMEM);
			bp[i].buff_addr_phys = htole64(rq->buf[i].paddr + XA_DQ_PKT_PAD);
			bp[i].buff_cookie = htole64(i + 1);
		}
		wmb();
		xa_idx_write(sc, rq->idx_bp + 1, 0);
		xa_idx_write(sc, rq->idx_bp, XA_DQ_BP_FILL);
		rq->rx_cons = 0;
		rq->bp_prod = XA_DQ_BP_FILL;
		device_printf(sc->dev, "mgmt: rxq%u bpool filled with %u x %u B buffers\n", q,
		    XA_DQ_BP_FILL, sc->dq_buf_sz);
	}
	if ((err = xa_dq_cmd(sc, "CC_PF_ENABLE", XA_CC_PF_ENABLE, NULL, 0, resp)) != 0)
		return (err);
	sc->dq_tx_prod = 0;
	sc->dq_enabled = true;
	sc->dp_stage = 4;
	/* The PF takes everything its ports pass up; each port keeps its own filter. */
	req[0] = 1;
	(void)xa_dq_cmd(sc, "CC_PF_PROMISC", XA_CC_PF_PROMISC, req, 1, resp);
	req[0] = 1;
	(void)xa_dq_cmd(sc, "CC_PF_MC_PROMISC", XA_CC_PF_MC_PROMISC, req, 1, resp);
	return (0);
}

/* Per-frame tx descriptor flags: no checksum is generated by the NPU. */
static uint32_t
xa_txd_flags(const uint8_t *f, uint32_t len, uint8_t *vlan_info)
{
	uint32_t flags = XA_TXD_GEN_L4_CSUM_NOT | XA_TXD_GEN_IPV4_CSUM_DIS | XA_TXD_SG_SINGLE_ENTRY;
	uint32_t l3 = ETHER_HDR_LEN, ihl = 0;
	uint16_t type = be16dec(f + 12);
	uint8_t l4 = 0;

	*vlan_info = 0;
	if (type == ETHERTYPE_VLAN && len >= ETHER_HDR_LEN + ETHER_VLAN_ENCAP_LEN) {
		*vlan_info = 1;
		l3 += ETHER_VLAN_ENCAP_LEN;
		type = be16dec(f + 16);
	}
	if (type == ETHERTYPE_IP && len >= l3 + 20) {
		ihl = f[l3] & 0xf;
		l4 = f[l3 + 9];
	} else if (type == ETHERTYPE_IPV6 && len >= l3 + 40) {
		ihl = 10;
		l4 = f[l3 + 6];
		flags |= XA_TXD_L3_IPV6;
	} else {
		flags |= XA_TXD_L3_OTHER;
		l4 = 0xff;
	}
	flags |= (l3 & 0x7f) | (ihl & 0x1f) << 8;
	if (l4 == IPPROTO_UDP)
		flags |= XA_TXD_L4_UDP;
	else if (l4 != IPPROTO_TCP)
		flags |= XA_TXD_L4_OTHER;
	return (flags);
}

static int
xa_port_transmit(if_t ifp, struct mbuf *m)
{
	struct xa_port *p = if_getsoftc(ifp);
	struct xa_softc *sc = p->sc;
	uint32_t cons, used, slot, len = m->m_pkthdr.len, ident = 0, hl;
	uint8_t *buf, *d, vlan_info, hdr[96];
	struct m_tag *mt;

	if (!sc->dq_enabled || !p->hw_open || len < ETHER_HDR_LEN ||
	    len + XA_PPORT_TAGLEN > XA_DQ_TXSLOT_SZ) {
		sc->tx_drop++;
		if_inc_counter(ifp, IFCOUNTER_OERRORS, 1);
		m_freem(m);
		return (0);
	}
	if (sc->fp_active &&
	    (mt = m_tag_locate(m, XA_FP_MTAG_COOKIE, XA_FP_MTAG_FLOW, NULL)) != NULL) {
		hl = MIN(len, (uint32_t)sizeof(hdr));
		m_copydata(m, 0, hl, hdr);
		ident = xa_fp_tx(sc, p, hdr, hl, (const struct xa_fp_tag *)mt);
	}
	mtx_lock(&sc->dq_tx_lock);
	cons = xa_idx_read(sc, XA_DQ_IDX_TX_PROD + 1) % XA_DQ_RING_LEN;
	used = (sc->dq_tx_prod + XA_DQ_RING_LEN - cons) % XA_DQ_RING_LEN;
	if (used >= XA_DQ_TXSLOTS) {
		mtx_unlock(&sc->dq_tx_lock);
		sc->tx_drop++;
		if_inc_counter(ifp, IFCOUNTER_OQDROPS, 1);
		m_freem(m);
		return (0);
	}
	slot = sc->dq_tx_prod % XA_DQ_TXSLOTS;
	buf = (uint8_t *)sc->dq_txs.vaddr + slot * XA_DQ_TXSLOT_SZ;
	memset(buf, 0, XA_PPORT_TAGLEN);
	be16enc(buf, (uint16_t)p->tag);
	buf[XA_PPORT_HLEN] = 1;		/* metadata valid; no IPsec SA */
	if (ident != 0) {
		/* the id this frame was received with */
		le32enc(buf + XA_PPORT_HLEN + 8, ident);
		sc->fp_tx_echo++;
	}
	m_copydata(m, 0, len, buf + XA_PPORT_TAGLEN);
	if (len < ETHER_MIN_LEN - ETHER_CRC_LEN) {
		memset(buf + XA_PPORT_TAGLEN + len, 0, ETHER_MIN_LEN - ETHER_CRC_LEN - len);
		len = ETHER_MIN_LEN - ETHER_CRC_LEN;
	}
	d = (uint8_t *)sc->dq_tx.vaddr + sc->dq_tx_prod * XA_DQ_RXTX_DESC;
	memset(d, 0, XA_DQ_RXTX_DESC);
	le32enc(d + 0, xa_txd_flags(buf + XA_PPORT_TAGLEN, len, &vlan_info));
	d[5] = vlan_info << 6;
	le16enc(d + XA_DESC_BYTE_CNT, len + XA_PPORT_TAGLEN);
	le64enc(d + XA_DESC_BUFFER_ADDR, sc->dq_txs.paddr + slot * XA_DQ_TXSLOT_SZ);
	le64enc(d + XA_DESC_COOKIE, sc->dq_tx_prod + 1);
	sc->dq_tx_prod = (sc->dq_tx_prod + 1) % XA_DQ_RING_LEN;
	wmb();
	xa_idx_write(sc, XA_DQ_IDX_TX_PROD, sc->dq_tx_prod);
	mtx_unlock(&sc->dq_tx_lock);
	sc->tx_total++;
	if_inc_counter(ifp, IFCOUNTER_OPACKETS, 1);
	if_inc_counter(ifp, IFCOUNTER_OBYTES, len);
	ETHER_BPF_MTAP(ifp, m);
	m_freem(m);
	return (0);
}

/* The data path's poll: notifications, the rx rings, the port agent's event ring. */
static void
xa_dp_poll(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;
	struct epoch_tracker et;
	uint32_t q, n = 0, rd, wr;

	if (sc->stopping || !sc->dp_poll_on)
		return;
	xa_notif_drain(sc);
	if (sc->dq_enabled && sc->giu_link_nudge) {
		/* the NPU brings its side up after link-up: show it the full pools again */
		sc->giu_link_nudge = false;
		for (q = 0; q < sc->dq_nq; q++)
			xa_idx_write(sc, sc->dq_q[q].idx_bp, sc->dq_q[q].bp_prod);
		device_printf(sc->dev, "mgmt: giu link-up, bpool producer indices re-published\n");
	}
	if (sc->dq_enabled) {
		CURVNET_SET_QUIET(vnet0);
		NET_EPOCH_ENTER(et);
		for (q = 0; q < sc->dq_nq; q++)
			n += xa_dq_rx(sc, &sc->dq_q[q]);
		NET_EPOCH_EXIT(et);
		CURVNET_RESTORE();
	}
	if (sc->nwa_ready) {
		rd = bus_read_4(sc->bar0, XA_NWA_WIN_OFFSET + XA_NWA_REG_EVT_RD_IDX);
		wr = bus_read_4(sc->bar0, XA_NWA_WIN_OFFSET + XA_NWA_REG_EVT_WR_IDX);
		if (rd != wr)
			bus_write_4(sc->bar0, XA_NWA_WIN_OFFSET + XA_NWA_REG_EVT_RD_IDX, wr);
	}
	if (!sc->stopping && sc->dp_poll_on)
		taskqueue_enqueue_timeout(sc->tq, &sc->dp_poll_task,
		    n != 0 ? 1 : MAX(1, xa_poll_idle_ms * hz / 1000));
}

/* One request and reply on the port agent's mailbox; returns the reply length or -errno. */
static int
xa_nwa_cmd(struct xa_softc *sc, const uint8_t *in, uint32_t in_len, uint8_t *out,
    uint32_t out_max)
{
	bus_size_t w = XA_NWA_WIN_OFFSET;
	uint32_t cmd_offs = bus_read_4(sc->bar0, w + XA_NWA_REG_CMD_OFFS);
	uint32_t cmd_len = bus_read_4(sc->bar0, w + XA_NWA_REG_CMD_LEN);
	uint32_t rlen, i;
	int t;

	if (cmd_offs != XA_NWA_READY_LEN || in_len % 4 != 0 || in_len > cmd_len)
		return (-EINVAL);
	for (t = 0; bus_read_4(sc->bar0, w + XA_NWA_REG_RCV_CTL) != 0; t++) {
		if (t >= 3000)
			return (-EBUSY);
		xa_sleep_ms(1);
	}
	for (i = 0; i < in_len; i += 4)
		bus_write_4(sc->bar0, w + cmd_offs + i, le32dec(in + i));
	bus_write_4(sc->bar0, w + XA_NWA_REG_REQ_LEN, in_len);
	wmb();
	bus_write_4(sc->bar0, w + XA_NWA_REG_REQ_CTL, XA_NWA_F_REQ_SENT);
	for (t = 0; bus_read_4(sc->bar0, w + XA_NWA_REG_RCV_CTL) != XA_NWA_F_REPL_SENT; t++) {
		if (t >= 5000)
			return (-ETIMEDOUT);
		xa_sleep_ms(1);
	}
	rlen = bus_read_4(sc->bar0, w + XA_NWA_REG_RCV_LEN);
	if (rlen > out_max || cmd_offs + in_len + rlen > XA_NWA_WIN_SIZE) {
		bus_write_4(sc->bar0, w + XA_NWA_REG_REQ_CTL, XA_NWA_F_REPL_RCVD);
		return (-EMSGSIZE);
	}
	for (i = 0; i < roundup2(rlen, 4) && i + 4 <= out_max; i += 4)
		le32enc(out + i, bus_read_4(sc->bar0, w + cmd_offs + in_len + i));
	bus_write_4(sc->bar0, w + XA_NWA_REG_REQ_CTL, XA_NWA_F_REPL_RCVD);
	return ((int)rlen);
}

/* PORT_ATTR get or set; returns the reply length (>= 8 with the status at +4) or -errno. */
static int
xa_nwa_port_attr(struct xa_softc *sc, bool set, uint32_t attr, uint32_t port,
    const void *param, uint32_t plen, uint8_t *rep)
{
	uint8_t req[32] = {};

	le32enc(req + 0, set ? XA_NWA_MSG_PORT_ATTR_SET : XA_NWA_MSG_PORT_ATTR_GET);
	le32enc(req + 4, attr);
	le32enc(req + 8, port);
	if (param != NULL && plen <= 16)
		memcpy(req + 16, param, plen);
	return (xa_nwa_cmd(sc, req, sizeof(req), rep, XA_NWA_REPLY_MAX));
}

/* Set one attribute of an external port; returns the NPU's status, 0 for success. */
static uint32_t
xa_port_hw_attr(struct xa_port *p, uint32_t attr, const void *par, uint32_t len, uint8_t *rep)
{
	int r;

	if (!XA_NWA_PORT_IS_EXT(p->flags))
		return (0);
	r = xa_nwa_port_attr(p->sc, true, attr, p->tag, par, len, rep);
	return (r >= 8 ? le32dec(rep + 4) : 0xffff);
}

/* The rpc facility's doorbell: write the data word the NPU published at the address it gave. */
static int
xa_rpc_dbell(struct xa_softc *sc)
{
	uint64_t addr;
	uint32_t data;

	if ((xa_ctrl_read(sc, XA_HS_OFFSET) & XA_HS_TARGET_H2T_READY) == 0 ||
	    xa_ctrl_read(sc, XA_CTRL_H2T_DBELL_CNT) == 0 || sc->bar4 == NULL)
		return (EAGAIN);
	addr = bus_read_8(sc->bar2, sc->ctrl_off + XA_CTRL_H2T_DBELL_MSG);
	data = xa_ctrl_read(sc, XA_CTRL_H2T_DBELL_MSG + 8);
	if (addr == 0 || addr + 4 > rman_get_size(sc->bar4))
		return (EAGAIN);
	bus_write_4(sc->bar4, addr, data);
	return (0);
}

static int
xa_rpc_wait_ack(struct xa_softc *sc, uint64_t cfg)
{
	int i;

	for (i = 0; i < 200; i++) {
		xa_sleep_ms(20);
		if (bus_read_8(sc->bar2, sc->ctrl_off + XA_RPC_WIN_OFFSET) != cfg)
			return (0);
	}
	return (ETIMEDOUT);
}

/* One low and one high priority ring. */
static int
xa_rpc_init(struct xa_softc *sc)
{
	bus_size_t win = sc->ctrl_off + XA_RPC_WIN_OFFSET;
	uint64_t q[XA_RPC_STATE_SIZE_Q] = {};
	uint64_t start = UINT64_MAX - 2 * XA_RPC_DESC_PER_RING;
	int err, i;

	device_printf(sc->dev, "rpc: h2t dbell cnt=%u addr=%#jx data=%#x handshake=%#x\n",
	    xa_ctrl_read(sc, XA_CTRL_H2T_DBELL_CNT),
	    (uintmax_t)bus_read_8(sc->bar2, sc->ctrl_off + XA_CTRL_H2T_DBELL_MSG),
	    xa_ctrl_read(sc, XA_CTRL_H2T_DBELL_MSG + 8), xa_ctrl_read(sc, XA_HS_OFFSET));
	bus_write_8(sc->bar2, win, 0);
	wmb();
	if ((err = xa_rpc_dbell(sc)) != 0) {
		device_printf(sc->dev, "rpc: h2t doorbell not available (%d)\n", err);
		return (err);
	}
	if ((err = xa_rpc_wait_ack(sc, 0)) != 0) {
		device_printf(sc->dev, "rpc: reset not acknowledged\n");
		return (err);
	}
	for (i = 0; i < 2; i++)
		if ((err = xa_dma_alloc(sc, &sc->rpc_buf[i], XA_RPC_AGG_BUF_SIZE)) != 0)
			return (err);
	/* cfg: magic, revision, one active high ring, reconfig not done */
	q[0] = XA_RPC_STATE_MAGIC | ((uint64_t)((u_int)ticks % 0xffff) << 32) | (1ULL << 48);
	q[9] = start;
	q[10] = start;
	q[11] = XA_RPC_RING_LO_OFFSET | ((uint64_t)XA_RPC_STATE_SIZE << 32);
	q[12] = XA_RPC_DESC_PER_RING;
	q[13] = start;
	q[14] = start;
	q[15] = XA_RPC_HI_RING_OFFSET | ((uint64_t)XA_RPC_HI_DESC_OFFSET << 32);
	q[16] = XA_RPC_DESC_PER_RING | (1ULL << 32) | (1ULL << 56);
	for (i = 0; i < (int)XA_RPC_STATE_SIZE_Q; i++)
		bus_write_8(sc->bar2, win + 8 * i, q[i]);
	wmb();
	err = xa_rpc_dbell(sc);
	if (err == 0)
		err = xa_rpc_wait_ack(sc, q[0]);
	if (err != 0) {
		device_printf(sc->dev, "rpc: reconfiguration not acknowledged (%#jx) ret=%d\n",
		    (uintmax_t)q[0], err);
		return (err);
	}
	xa_sleep_ms(100);
	sc->rpc_posted = start;
	sc->rpc_ready = true;
	device_printf(sc->dev, "rpc: configured, 1 high priority ring, cfg %#jx -> %#jx\n",
	    (uintmax_t)q[0], (uintmax_t)bus_read_8(sc->bar2, win));
	return (0);
}

/*
 * One command on the high priority ring. Returns the handler's return code (>= 0) or a negative
 * errno. Sleeps: control thread only.
 */
static int
xa_rpc_xfer(struct xa_softc *sc, uint8_t cmd, const void *in, uint32_t in_sz, void *out,
    uint32_t out_sz, uint32_t *out_len)
{
	bus_size_t win = sc->ctrl_off + XA_RPC_WIN_OFFSET, desc;
	uint8_t *buf;
	uint64_t posted;
	int r, i;

	if (in_sz > XA_RPC_USERDATA_MAX || out_sz > XA_RPC_USERDATA_MAX)
		return (-EINVAL);
	sx_xlock(&sc->rpc_lock);
	if (!sc->rpc_ready) {
		r = sc->rpc_failed ? ENODEV : xa_rpc_init(sc);
		if (r != 0) {
			sc->rpc_failed = true;
			sx_xunlock(&sc->rpc_lock);
			return (-r);
		}
	}
	buf = sc->rpc_buf[1].vaddr;
	memset(buf, 0, XA_RPC_BUF_DESC_SIZE + roundup2(MAX(in_sz, out_sz), 8) + 8);
	le16enc(buf, (uint16_t)out_sz);
	buf[3] = cmd;
	if (in_sz != 0)
		memcpy(buf + XA_RPC_BUF_DESC_SIZE, in, in_sz);
	desc = win + XA_RPC_HI_DESC_OFFSET +
	    XA_RPC_BAR_DESC_SIZE * (sc->rpc_posted & (XA_RPC_DESC_PER_RING - 1));
	bus_write_8(sc->bar2, desc, sc->rpc_buf[1].paddr);
	bus_write_8(sc->bar2, desc + 8, in_sz | ((uint64_t)XA_RPC_DESC_NO_AGG_DMA << 16));
	wmb();
	posted = ++sc->rpc_posted;
	bus_write_8(sc->bar2, win + XA_RPC_HI_RING_OFFSET, posted);
	r = xa_rpc_dbell(sc);
	if (r != 0) {
		sx_xunlock(&sc->rpc_lock);
		return (-r);
	}
	r = -ETIMEDOUT;
	for (i = 0; i < 500; i++) {
		/* response: rc, descriptor_done, unused, magic_seed, payload_len */
		if (atomic_load_8(&buf[2]) != 0) {
			uint32_t plen = le16dec(buf + 6);
			uint32_t exp = (uint32_t)(le64dec(buf) + posted);

			if (plen <= XA_RPC_USERDATA_MAX &&
			    le32dec(buf + XA_RPC_BUF_DESC_SIZE + roundup2(plen, 4)) == exp) {
				uint16_t rc = le16dec(buf);

				r = (rc & XA_RPC_RC_ERRNO_BIT) != 0 ?
				    -(int)(rc & ~XA_RPC_RC_ERRNO_BIT) : rc;
				if (out != NULL && plen != 0) {
					plen = MIN(plen, out_sz);
					memcpy(out, buf + XA_RPC_BUF_DESC_SIZE, plen);
					if (out_len != NULL)
						*out_len = plen;
				}
				break;
			}
		}
		xa_sleep_ms(1);
	}
	sx_xunlock(&sc->rpc_lock);
	return (r);
}

static int
xa_fp_nhop(struct xa_softc *sc, uint32_t conn, uint32_t dir, uint16_t rev, const struct xa_fp_dir *d)
{
	uint8_t b[32] = {};

	le32enc(b, conn * 2 + dir);
	b[4] = 1;			/* resolved */
	b[5] = (uint8_t)rev;
	memcpy(b + 8, d->dmac, ETHER_ADDR_LEN);
	memcpy(b + 14, d->smac, ETHER_ADDR_LEN);
	be16enc(b + 20, ETHERTYPE_IP);
	b[26] = XA_NHOP_FLAG_L3;
	b[27] = d->lif;
	le16enc(b + 28, d->mtu);
	sc->fp_n_nhop++;
	return (xa_rpc_xfer(sc, XA_RPC_CMD_NHOP_PROGRAM, b, sizeof(b), NULL, 0, NULL));
}

static void
xa_fp_mflow_fill(struct xa_softc *sc, uint8_t *m, uint32_t conn, uint16_t rev, uint32_t dir,
    uint32_t ident)
{
	uint32_t to = (uint32_t)xa_fp_mflow_to;

	if (to == 0 && sc->fp_pi_ret == 0 && sc->fp_pi_len >= 232)
		to = le32dec(sc->fp_pi + 196);
	le32enc(m, ident & XA_FP_MFLOW_IDENT_MASK);
	le32enc(m + 4, (XA_FP_MF_ACT_FWD << 16) | (dir << 23) |
	    (((uint32_t)xa_fp_bridge_ctl & 0xf) << 24) | (XA_FP_MF_ACTIVE << 28));
	le32enc(m + 12, conn);
	le16enc(m + 18, rev);
	le32enc(m + 20, (conn * 2 + dir) | ((uint32_t)(uint8_t)rev << 24));
	le32enc(m + 28, to != 0 ? to : 10);
}

/*
 * The connection with its translation, and the directions known so far. Direction 0 is the
 * one seen first: what changed between its received and its sent form is the NAT. The NPU's
 * own TCP window check is left off; it is given the window scale each side offered in its SYN.
 */
static int
xa_fp_flow_create(struct xa_softc *sc, uint32_t conn, const struct xa_fp_slot *s,
    const uint32_t *dirs, uint32_t n)
{
	const struct xa_fp_tuple *in = &s->in[0], *out = &s->out[0];
	bool snat = in->saddr != out->saddr || in->sport != out->sport;
	bool dnat = in->daddr != out->daddr || in->dport != out->dport;
	uint8_t b[180] = {};
	uint32_t i;

	le32enc(b, conn);
	le32enc(b + 4, s->rev | ((uint32_t)dnat << 19) | ((uint32_t)snat << 20) |
	    (XA_FP_CONN_VERDICT_CUT_THRU << 21) | (XA_FP_CONN_VALID << 30));
	if (in->proto == IPPROTO_TCP)
		le32enc(b + 80, (1U << 3) | ((uint32_t)s->ws[1] << 16) | ((uint32_t)s->ws[0] << 24));
	if (snat) {
		memcpy(b + 84, &in->saddr, 4);
		memcpy(b + 92, &out->saddr, 4);
		memcpy(b + 102, &in->sport, 2);
		memcpy(b + 106, &out->sport, 2);
	}
	if (dnat) {
		memcpy(b + 88, &in->daddr, 4);
		memcpy(b + 96, &out->daddr, 4);
		memcpy(b + 100, &in->dport, 2);
		memcpy(b + 104, &out->dport, 2);
	}
	le32enc(b + 112, n == 2 ? 3 : 1);
	for (i = 0; i < n; i++)
		xa_fp_mflow_fill(sc, b + 116 + 32 * i, conn, s->rev, dirs[i], s->d[dirs[i]].want);
	sc->fp_n_create++;
	return (xa_rpc_xfer(sc, XA_RPC_CMD_FLOW_CREATE_FP, b, sizeof(b), NULL, 0, NULL));
}

/*
 * Control thread: programs what xa_fp_tx() queued and takes back connections that ended
 * (FIN or RST seen, not seen by the host for fp_idle_s, offload switched off).
 */
static void
xa_fp_work(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;
	bool any = false;
	uint32_t i;

	if (sc->stopping || !sc->rpc_ready)
		return;
	for (i = 0; i < XA_FP_SLOTS; i++) {
		struct xa_fp_slot *s = &sc->fp_slot[i], c;
		uint32_t dirs[2], n = 0, k;
		int r_nh = 0, r = 0;

		mtx_lock(&sc->fp_lock);
		if (!s->used) {
			mtx_unlock(&sc->fp_lock);
			continue;
		}
		if (!sc->fp_active || xa_fp_max_flows <= 0 ||
		    (u_int)(ticks - s->t_seen) > (u_int)((s->have[0] && s->have[1]) ?
		    MAX(10, xa_fp_idle_s) : XA_FP_HALF_S) * (u_int)hz)
			s->dead = true;
		c = *s;
		s->d[0].pending = false;
		s->d[1].pending = false;
		mtx_unlock(&sc->fp_lock);

		if (c.dead) {
			uint8_t rq[8] = {}, rs[64] = {};
			uint32_t rl = 0;

			if (c.created) {
				le32enc(rq, i);
				le16enc(rq + 4, c.rev);
				r = xa_rpc_xfer(sc, XA_RPC_CMD_CONN_RECLAIM_FP, rq, sizeof(rq), rs,
				    sizeof(rs), &rl);
				sc->fp_rc_reclaim = r;
				if (r != 0)
					sc->fp_n_err++;
				if (sc->fp_n_reclaim++ < 8)
					device_printf(sc->dev, "fp: reclaim conn=%u rev=%u ret=%d len=%u "
					    "%32D\n", i, c.rev, r, rl, rs, " ");
			}
			/*
			 * The revision follows the NPU's own count for this index, which moves
			 * only when a connection it held is taken back.
			 */
			mtx_lock(&sc->fp_lock);
			memset(s, 0, sizeof(*s));
			s->rev = c.rev + (c.created ? 1 : 0);
			mtx_unlock(&sc->fp_lock);
			continue;
		}
		any = true;
		for (k = 0; k < 2; k++) {
			if (!c.d[k].pending)
				continue;
			r = xa_fp_nhop(sc, i, k, c.rev, &c.d[k]);
			if (r != 0)
				r_nh = r;
			dirs[n++] = k;
		}
		if (n == 0)
			continue;
		sc->fp_rc_nhop = r_nh;
		if (!c.created) {
			r = xa_fp_flow_create(sc, i, &c, dirs, n);
			sc->fp_rc_create = r;
			if (sc->fp_n_create <= 8)
				device_printf(sc->dev, "fp: flow create conn=%u rev=%u proto=%u "
				    "%u.%u.%u.%u:%u -> %u.%u.%u.%u:%u nat=%s%s dirs=%u "
				    "mflow=0x%08x/0x%08x lif=%u/%u nhop ret=%d create ret=%d\n",
				    i, c.rev, c.in[0].proto,
				    ((const uint8_t *)&c.in[0].saddr)[0], ((const uint8_t *)&c.in[0].saddr)[1],
				    ((const uint8_t *)&c.in[0].saddr)[2], ((const uint8_t *)&c.in[0].saddr)[3],
				    ntohs(c.in[0].sport),
				    ((const uint8_t *)&c.in[0].daddr)[0], ((const uint8_t *)&c.in[0].daddr)[1],
				    ((const uint8_t *)&c.in[0].daddr)[2], ((const uint8_t *)&c.in[0].daddr)[3],
				    ntohs(c.in[0].dport),
				    (c.in[0].saddr != c.out[0].saddr || c.in[0].sport != c.out[0].sport) ?
				    "s" : "-",
				    (c.in[0].daddr != c.out[0].daddr || c.in[0].dport != c.out[0].dport) ?
				    "d" : "-", n, c.d[0].pending ? c.d[0].want : 0,
				    c.d[1].pending ? c.d[1].want : 0, c.d[0].lif, c.d[1].lif, r_nh, r);
		} else {
			for (k = 0; k < n; k++) {
				uint8_t m[32] = {};
				int r1;

				xa_fp_mflow_fill(sc, m, i, c.rev, dirs[k], c.d[dirs[k]].want);
				r1 = xa_rpc_xfer(sc, XA_RPC_CMD_MFLOW_PROGRAM, m, sizeof(m), NULL, 0, NULL);
				sc->fp_rc_mflow = r1;
				if (r1 != 0)
					r = r1;
				if (sc->fp_n_mflow++ < 16)
					device_printf(sc->dev, "fp: mflow program conn=%u dir=%u "
					    "mflow=0x%08x lif=%u ret=%d\n", i, dirs[k],
					    c.d[dirs[k]].want, c.d[dirs[k]].lif, r1);
			}
		}
		if (r != 0 || r_nh != 0)
			sc->fp_n_err++;
		mtx_lock(&sc->fp_lock);
		if (s->used && s->rev == c.rev) {
			if (r == 0)
				s->created = true;
			for (k = 0; k < n; k++) {
				/* on failure too: do not retry on every frame */
				s->d[dirs[k]].prog = c.d[dirs[k]].want;
				s->d[dirs[k]].t_prog = ticks;
			}
		}
		mtx_unlock(&sc->fp_lock);
	}
	if (any && !sc->stopping)
		taskqueue_enqueue_timeout(sc->ctq, &sc->fp_task, 2 * hz);
}

/* Tell the NPU to offload: state revisions, the live uid connections carry, the fw word. */
static void
xa_fp_apply(struct xa_softc *sc)
{
	uint8_t rev[2] = {}, uid[4] = {}, cfg[4];

	le32enc(cfg, (uint32_t)xa_fp_cfg | XA_FP_FW_CFG_OFFLOAD);
	sc->fp_ret[0] = xa_rpc_xfer(sc, XA_RPC_CMD_FW_STATE_REV_SET, rev, sizeof(rev), NULL, 0, NULL);
	sc->fp_ret[1] = xa_rpc_xfer(sc, XA_RPC_CMD_FW_L3_FWD_STATE_REV_SET, rev, sizeof(rev), NULL,
	    0, NULL);
	sc->fp_rc_luid = xa_rpc_xfer(sc, XA_RPC_CMD_ADD_LIVE_UID, uid, sizeof(uid), NULL, 0, NULL);
	sc->fp_ret[2] = xa_rpc_xfer(sc, XA_RPC_CMD_FW_CFG_PARAMS_SET, cfg, sizeof(cfg), NULL, 0, NULL);
	sc->fp_cfg_sent = le32dec(cfg);
	sc->fp_active = sc->fp_ret[0] == 0 && sc->fp_ret[1] == 0 && sc->fp_ret[2] == 0;
	device_printf(sc->dev, "fp: enable: fw_state_rev ret=%d l3_fwd_rev ret=%d live_uid ret=%d "
	    "fw_cfg=0x%x ret=%d -> offload %s\n", sc->fp_ret[0], sc->fp_ret[1], sc->fp_rc_luid,
	    sc->fp_cfg_sent, sc->fp_ret[2], sc->fp_active ? "on" : "off");
}

/* Register a port's logical interface and its tag with the NPU, or mark it disabled. */
static void
xa_port_lif(struct xa_port *p, bool up)
{
	struct xa_softc *sc = p->sc;
	uint8_t lif[18] = {}, pp[4] = {};
	uint32_t n = 0;
	uint16_t mask;

	if (xa_rpc_lif == 0 || !XA_NWA_PORT_IS_EXT(p->flags))
		return;
	if (up && !sc->fp_started) {
		sc->fp_started = true;
		sc->fp_pi_ret = xa_rpc_xfer(sc, XA_RPC_CMD_PLATFORM_READ, NULL, 0, sc->fp_pi,
		    sizeof(sc->fp_pi), &n);
		sc->fp_pi_len = n;
		if (sc->fp_pi_ret != 0 || n < 232)
			device_printf(sc->dev, "rpc: PLATFORM_READ ret=%d len=%u\n", sc->fp_pi_ret, n);
		else
			device_printf(sc->dev, "rpc: platform '%.64s' version '%.64s' len=%u cores=%u "
			    "max_ifaces=%u\n", sc->fp_pi, sc->fp_pi + 64, n, sc->fp_pi[193],
			    sc->fp_pi[194]);
		if (xa_fp_enable != 0)
			xa_fp_apply(sc);
	}
	/* index: vlan id 0, interface id from bit 12 */
	le32enc(lif, (uint32_t)p->lif << 12);
	memcpy(lif + 4, p->mac, ETHER_ADDR_LEN);
	le16enc(lif + 10, (uint16_t)if_getmtu(p->ifp));
	p->lif_l2 = xa_fp_enable != 0 && xa_fp_lif_l2 != 0 &&
	    (if_getflags(p->ifp) & (IFF_PROMISC | IFF_PPROMISC)) != 0;
	le16enc(lif + 12, (p->lif_l2 ? XA_LIF_FWD_MODE_L2 : XA_LIF_FWD_MODE_L3) | (up ? 0 : 0x4));
	lif[14] = 1;
	mask = !up ? XA_LIF_M_ADMIN_DISABLED : p->lif_added ? XA_LIF_M_UPDATE : 0xff;
	le16enc(lif + 16, mask);
	p->lif_ret = xa_rpc_xfer(sc, XA_RPC_CMD_LIF_ADD_UPDATE, lif, sizeof(lif), NULL, 0, NULL);
	if (up && mask == 0xff && p->lif_ret == XA_SP2FP_RC_INVALID_PARAMETER) {
		/* the NPU still holds this LIF: update it */
		mask = XA_LIF_M_UPDATE;
		le16enc(lif + 16, mask);
		p->lif_ret = xa_rpc_xfer(sc, XA_RPC_CMD_LIF_ADD_UPDATE, lif, sizeof(lif), NULL, 0,
		    NULL);
	}
	if (up && p->lif_ret == 0) {
		p->lif_added = true;
		pp[0] = p->lif;
		le16enc(pp + 2, (uint16_t)p->tag);
		p->pp_ret = xa_rpc_xfer(sc, XA_RPC_CMD_PPORT_UPDATE, pp, sizeof(pp), NULL, 0, NULL);
	}
	device_printf(sc->dev, "%s: rpc LIF %s iface_id=%u tag=%#x mask=%#x ret=%d pport ret=%d\n",
	    if_name(p->ifp), !up ? "admin-disable" : mask == 0xff ? "add" : "update", p->lif, p->tag,
	    mask, p->lif_ret, p->pp_ret);
}

static bool
xa_port_is_internal_tag(uint32_t tag)
{
	return (tag == 0 || tag == 0x8000);
}

/* The label on the front of the appliance for a port tag. */
static void
xa_port_label(uint32_t tag, char *buf, size_t len)
{
	static const uint8_t direct[] = { 0, 9, 12, 10, 11 };

	if (tag >= 1 && tag <= 4)
		snprintf(buf, len, "Port%u", direct[tag]);
	else if (tag >= 0x8100 && tag <= 0x8800 && (tag & 0xff) == 0)
		snprintf(buf, len, "Port%u", (tag >> 8) & 0xf);
	else if (tag == 0x8900 || tag == 0x8a00)
		snprintf(buf, len, "PortF%u", ((tag >> 8) & 0xf) - 8);
	else
		snprintf(buf, len, "internal");
}

/*
 * Bring each port's NPU side in line with its interface: MTU, address and state when it goes
 * up, state down when it goes down, promiscuous as the interface flag says. Control thread.
 */
static void
xa_port_sync(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;
	uint8_t *rep;
	uint32_t i, st_mtu, st_mac, st, v32;
	uint8_t v;

	if (sc->stopping || sc->nports == 0)
		return;
	rep = malloc(XA_NWA_REPLY_MAX, M_DEVBUF, M_WAITOK | M_ZERO);
	for (i = 0; i < sc->nports; i++) {
		struct xa_port *p = &sc->port[i];
		int fl = if_getflags(p->ifp);
		bool want = (fl & IFF_UP) != 0;
		bool promisc = (fl & (IFF_PROMISC | IFF_PPROMISC)) != 0;

		if (want && !p->hw_open) {
			v32 = htole32((uint32_t)if_getmtu(p->ifp));
			st_mtu = xa_port_hw_attr(p, XA_NWA_ATTR_MTU, &v32, 4, rep);
			st_mac = xa_port_hw_attr(p, XA_NWA_ATTR_MAC, p->mac, ETHER_ADDR_LEN, rep);
			v = 1;
			st = xa_port_hw_attr(p, XA_NWA_ATTR_STATE, &v, 1, rep);
			if (st != 0) {
				device_printf(sc->dev, "%s: STATE up refused, status %u\n",
				    if_name(p->ifp), st);
				continue;
			}
			/* all multicast in, so ARP, IPv6 and DHCP work without a filter list */
			v = 1;
			(void)xa_port_hw_attr(p, XA_NWA_ATTR_ALLMULTI, &v, 1, rep);
			p->hw_open = true;
			p->hw_promisc = false;
			xa_port_lif(p, true);
			if_setdrvflagbits(p->ifp, IFF_DRV_RUNNING, IFF_DRV_OACTIVE);
			device_printf(sc->dev, "%s: open, status mtu=%u mac=%u\n", if_name(p->ifp),
			    st_mtu, st_mac);
		} else if (!want && p->hw_open) {
			if (sc->rpc_ready)
				xa_port_lif(p, false);
			v = 0;
			(void)xa_port_hw_attr(p, XA_NWA_ATTR_STATE, &v, 1, rep);
			p->hw_open = false;
			if_setdrvflagbits(p->ifp, 0, IFF_DRV_RUNNING);
			device_printf(sc->dev, "%s: closed\n", if_name(p->ifp));
		}
		if (p->hw_open && p->hw_promisc != promisc) {
			v = promisc;
			if (xa_port_hw_attr(p, XA_NWA_ATTR_PROMISC, &v, 1, rep) == 0) {
				p->hw_promisc = promisc;
				device_printf(sc->dev, "%s: promiscuous %s\n", if_name(p->ifp),
				    promisc ? "on" : "off");
			}
			/* a bridge member is registered in layer-2 mode when offload is on */
			if (xa_fp_enable != 0 && xa_fp_lif_l2 != 0 && sc->rpc_ready && p->lif_l2 != promisc)
				xa_port_lif(p, true);
		}
	}
	free(rep, M_DEVBUF);
}

/* Each port's link state, every two seconds, mirrored to its interface. Control thread. */
static void
xa_link_poll(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;
	uint8_t req[16], *rep;
	uint32_t i;
	bool up;
	int r;

	if (sc->stopping)
		return;
	rep = malloc(XA_NWA_REPLY_MAX, M_DEVBUF, M_WAITOK | M_ZERO);
	for (i = 0; i < sc->nports; i++) {
		struct xa_port *p = &sc->port[i];

		if (xa_port_is_internal_tag(p->tag))
			continue;
		memset(req, 0, sizeof(req));
		le32enc(req, XA_NWA_MSG_ALL_COMB_PORT_INFO);
		le32enc(req + 4, 1);
		le32enc(req + 12, p->tag);
		r = xa_nwa_cmd(sc, req, sizeof(req), rep, XA_NWA_REPLY_MAX);
		if (r < 16 || le32dec(rep + 4) != 0)
			continue;
		up = rep[8] == 1;
		if (r >= 16)
			p->speed = le32dec(rep + 12);
		if (up == p->link)
			continue;
		p->link = up;
		if_link_state_change(p->ifp, up ? LINK_STATE_UP : LINK_STATE_DOWN);
		device_printf(sc->dev, "%s tag=%#x link %s\n", if_name(p->ifp), p->tag,
		    up ? "up" : "down");
	}
	free(rep, M_DEVBUF);
	if (!sc->stopping)
		taskqueue_enqueue_timeout(sc->ctq, &sc->link_task, 2 * hz);
}

static void
xa_port_if_init(void *arg)
{
	struct xa_port *p = arg;

	taskqueue_enqueue(p->sc->ctq, &p->sc->port_task);
}

static int
xa_port_if_ioctl(if_t ifp, u_long cmd, caddr_t data)
{
	struct xa_port *p = if_getsoftc(ifp);
	struct ifreq *ifr = (struct ifreq *)data;

	switch (cmd) {
	case SIOCSIFMTU:
		if (ifr->ifr_mtu < ETHERMIN || ifr->ifr_mtu > (int)XA_PORT_MTU)
			return (EINVAL);
		if_setmtu(ifp, ifr->ifr_mtu);
		return (0);
	case SIOCSIFFLAGS:
		taskqueue_enqueue(p->sc->ctq, &p->sc->port_task);
		return (0);
	case SIOCADDMULTI:
	case SIOCDELMULTI:
		return (0);
	case SIOCSIFMEDIA:
	case SIOCGIFMEDIA:
		return (ifmedia_ioctl(ifp, ifr, &p->media, cmd));
	default:
		return (ether_ioctl(ifp, cmd, data));
	}
}

static void
xa_port_if_qflush(if_t ifp __unused)
{
}

static int
xa_media_change(if_t ifp __unused)
{
	return (0);
}

static void
xa_media_status(if_t ifp, struct ifmediareq *ifmr)
{
	struct xa_port *p = if_getsoftc(ifp);

	ifmr->ifm_status = IFM_AVALID;
	ifmr->ifm_active = IFM_ETHER | IFM_AUTO;
	if (p->link)
		ifmr->ifm_status |= IFM_ACTIVE;
}

static void
xa_port_add(struct xa_softc *sc, uint32_t tag, uint32_t flags, const uint8_t *mac,
    uint32_t max_mtu, bool oper_up, uint32_t feat, uint8_t *rep)
{
	static const uint8_t zero[ETHER_ADDR_LEN];
	struct xa_port *p;
	char label[16];
	uint32_t v32;
	int r;

	if (sc->nports >= XA_MAX_PORTS || (mac[0] & 1) != 0 ||
	    memcmp(mac, zero, ETHER_ADDR_LEN) == 0)
		return;
	p = &sc->port[sc->nports];
	memset(p, 0, sizeof(*p));
	p->sc = sc;
	p->tag = tag;
	p->flags = flags;
	p->lif = (uint8_t)sc->nports;
	p->max_mtu = max_mtu;
	memcpy(p->mac, mac, ETHER_ADDR_LEN);
	p->ifp = if_alloc(IFT_ETHER);
	if_setsoftc(p->ifp, p);
	if_initname(p->ifp, "mvp", sc->nports);
	if_setflags(p->ifp, IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST);
	if_setinitfn(p->ifp, xa_port_if_init);
	if_setioctlfn(p->ifp, xa_port_if_ioctl);
	if_settransmitfn(p->ifp, xa_port_transmit);
	if_setqflushfn(p->ifp, xa_port_if_qflush);
	if_setbaudrate(p->ifp, IF_Gbps(1));
	ifmedia_init(&p->media, 0, xa_media_change, xa_media_status);
	ifmedia_add(&p->media, IFM_ETHER | IFM_AUTO, 0, NULL);
	ifmedia_set(&p->media, IFM_ETHER | IFM_AUTO);
	if_setcapabilities(p->ifp, IFCAP_LINKSTATE);
	if_setcapenable(p->ifp, IFCAP_LINKSTATE);
	ether_ifattach(p->ifp, p->mac);
	if_setmtu(p->ifp, XA_PORT_MTU);
	p->link = oper_up && !xa_port_is_internal_tag(tag);
	if_link_state_change(p->ifp, p->link ? LINK_STATE_UP : LINK_STATE_DOWN);
	xa_port_label(tag, label, sizeof(label));
	device_printf(sc->dev, "%s: tag=%#x is fascia %s (%s), %6D\n", if_name(p->ifp), tag, label,
	    XA_NWA_PORT_IS_EXT(flags) ? "ext" : (flags & XA_NWA_LAG_PORT_FLAG) != 0 ? "lag" : "int",
	    p->mac, ":");
	sc->nports++;
	if (XA_NWA_PORT_IS_EXT(flags)) {
		v32 = htole32(feat & XA_PPORT_HW_F_MASK);
		r = xa_nwa_port_attr(sc, true, XA_NWA_ATTR_FEATURES, tag, &v32, 4, rep);
		if (r < 8 || le32dec(rep + 4) != 0)
			device_printf(sc->dev, "%s: FEATURES %#x ret=%d status=%u\n", if_name(p->ifp),
			    feat & XA_PPORT_HW_F_MASK, r, r >= 8 ? le32dec(rep + 4) : 0xffff);
	}
}

/* SWITCH_INIT lists the ports; each one's state, speed and address follow, then its interface. */
static int
xa_nwa_ports(struct xa_softc *sc)
{
	uint32_t tags[XA_MAX_PORTS], pflags[XA_MAX_PORTS], mtus[XA_MAX_PORTS], feat[XA_MAX_PORTS];
	uint8_t req[4], mac[ETHER_ADDR_LEN], *rep;
	uint32_t np, i, oper, speed;
	int rlen, r;

	rep = malloc(XA_NWA_REPLY_MAX, M_DEVBUF, M_WAITOK | M_ZERO);
	le32enc(req, XA_NWA_MSG_SWITCH_INIT);
	rlen = xa_nwa_cmd(sc, req, sizeof(req), rep, XA_NWA_REPLY_MAX);
	if (rlen < 12) {
		device_printf(sc->dev, "nwa: SWITCH_INIT failed ret=%d\n", rlen);
		free(rep, M_DEVBUF);
		return (EIO);
	}
	np = MIN(le32dec(rep + 8), ((uint32_t)rlen - 12) / XA_NWA_PORT_SZ);
	device_printf(sc->dev, "nwa: SWITCH_INIT rlen=%d type=%u status=%u ports=%u\n", rlen,
	    le32dec(rep), le32dec(rep + 4), np);
	np = MIN(np, XA_MAX_PORTS);
	for (i = 0; i < np; i++) {
		const uint8_t *e = rep + 12 + i * XA_NWA_PORT_SZ;

		tags[i] = le16dec(e);
		pflags[i] = le16dec(e + 2);
		mtus[i] = le16dec(e + 4);
		feat[i] = le32dec(e + 12) | le32dec(e + 16);
	}
	CURVNET_SET_QUIET(vnet0);
	for (i = 0; i < np; i++) {
		oper = speed = 0;
		memset(mac, 0, sizeof(mac));
		r = xa_nwa_port_attr(sc, false, XA_NWA_ATTR_OPER_STATE, tags[i], NULL, 0, rep);
		if (r >= 9 && le32dec(rep + 4) == 0)
			oper = rep[8];
		r = xa_nwa_port_attr(sc, false, XA_NWA_ATTR_SPEED, tags[i], NULL, 0, rep);
		if (r >= 12 && le32dec(rep + 4) == 0)
			speed = le32dec(rep + 8);
		r = xa_nwa_port_attr(sc, false, XA_NWA_ATTR_MAC, tags[i], NULL, 0, rep);
		if (r >= 14 && le32dec(rep + 4) == 0)
			memcpy(mac, rep + 8, ETHER_ADDR_LEN);
		device_printf(sc->dev, "nwa: port[%u] tag=%#x flags=%#x max_mtu=%u oper=%u speed=%u "
		    "mac=%6D\n", i, tags[i], pflags[i], mtus[i], oper, speed, mac, ":");
		xa_port_add(sc, tags[i], pflags[i], mac, mtus[i], oper == 1, feat[i], rep);
	}
	CURVNET_RESTORE();
	free(rep, M_DEVBUF);
	return (0);
}

/* The whole data path, in the order the Linux driver uses. Control thread. */
static void
xa_dp_init(void *arg, int pending __unused)
{
	struct xa_softc *sc = arg;
	uint8_t resp[XA_MGMT_RESP_LEN];
	uint32_t v0 = 0, v4 = 0;
	int err, i;

	if (sc->stopping || xa_datapath == 0) {
		xa_hold_release(sc, "data path off");
		return;
	}
	sc->dp_stage = 1;
	if ((err = xa_giu_init(sc)) != 0) {
		xa_dp_fail(sc, err, "giu bring-up");
		return;
	}
	sc->dp_stage = 2;
	err = xa_dq_cmd(sc, "CC_PF_MGMT_ECHO", XA_CC_PF_MGMT_ECHO, NULL, 0, resp);
	if (err != 0) {
		xa_dp_fail(sc, err, "mgmt echo");
		return;
	}
	err = xa_mgmt_cmd(sc, XA_CC_GET_CAPABILITIES, NULL, 0, false, resp);
	sc->dq_buf_sz = le32dec(resp + 5);
	sc->dq_dma_engines = resp[9];
	device_printf(sc->dev, "mgmt: CC_GET_CAPABILITIES ret=%d status=%#04x flags=%#x max_buf=%u "
	    "egress_dma_engines=%u\n", err, resp[0], le32dec(resp + 1), sc->dq_buf_sz,
	    sc->dq_dma_engines);
	if (err != 0 || sc->dq_buf_sz == 0 || sc->dq_buf_sz > 65536) {
		xa_dp_fail(sc, err != 0 ? err : EINVAL, "capabilities");
		return;
	}
	if ((err = xa_dq_setup(sc)) != 0) {
		xa_dp_fail(sc, err, "data queue setup");
		return;
	}
	device_printf(sc->dev, "data path enabled: %u rx queue(s), polled\n", sc->dq_nq);
	sc->dp_poll_on = true;
	taskqueue_enqueue_timeout(sc->tq, &sc->dp_poll_task, 1);

	/* the port agent shows a signature when it is ready; it can take minutes after power-on */
	for (i = 0; i < xa_nwa_wait_s; i++) {
		v0 = bus_read_4(sc->bar0, XA_NWA_WIN_OFFSET);
		v4 = bus_read_4(sc->bar0, XA_NWA_WIN_OFFSET + 4);
		if (v0 == XA_NWA_READY_MAGIC && v4 == XA_NWA_READY_LEN)
			break;
		if (sc->stopping)
			return;
		if (i % 10 == 0)
			device_printf(sc->dev, "nwa facility not ready yet: %#010x %#010x\n", v0, v4);
		xa_sleep_ms(1000);
	}
	if (v0 != XA_NWA_READY_MAGIC || v4 != XA_NWA_READY_LEN) {
		xa_dp_fail(sc, ETIMEDOUT, "nwa ready");
		return;
	}
	sc->nwa_ready = true;
	sc->dp_stage = 5;
	device_printf(sc->dev, "nwa facility ready\n");

	/* the first port command follows the NPU's link-up notification by about six seconds */
	for (i = 0; i < XA_NWA_LINK_WAIT_S && !sc->giu_link_up && !sc->stopping; i++)
		xa_sleep_ms(1000);
	if (!sc->giu_link_up)
		device_printf(sc->dev, "nwa: no giu link-up seen, sending port commands anyway\n");
	else
		while ((int)(ticks - sc->giu_link_ticks) < XA_NWA_AFTER_LINK_S * hz && !sc->stopping)
			xa_sleep_ms(200);
	if (sc->stopping)
		return;
	if ((err = xa_nwa_ports(sc)) != 0) {
		xa_dp_fail(sc, err, "port list");
		return;
	}
	sc->dp_stage = 6;
	device_printf(sc->dev, "%u port interface(s) created\n", sc->nports);
	xa_hold_release(sc, "port interfaces created");
	taskqueue_enqueue(sc->ctq, &sc->port_task);
	taskqueue_enqueue_timeout(sc->ctq, &sc->link_task, 2 * hz);
}

static int
xa_start(struct xa_softc *sc)
{
	int err;

	if (sc->started)
		return (EBUSY);
	sc->started = true;
	err = xa_read_fmap(sc);
	if (err != 0) {
		device_printf(sc->dev, "facility map not read: %d\n", err);
		sc->last_err = err;
		return (err);
	}
	err = xa_handshake(sc);
	if (err != 0) {
		device_printf(sc->dev, "handshake not completed: %d\n", err);
		sc->last_err = err;
		return (err);
	}
	mtx_lock(&sc->lock);
	sc->hb_on = true;
	xa_heartbeat(sc);
	mtx_unlock(&sc->lock);
	device_printf(sc->dev, "handshake complete, heartbeat running\n");
	taskqueue_enqueue(sc->tq, &sc->mg_init_task);
	return (0);
}

static int
xa_sysctl_start(SYSCTL_HANDLER_ARGS)
{
	struct xa_softc *sc = arg1;
	int error, v = 0;

	error = sysctl_handle_int(oidp, &v, 0, req);
	if (error != 0 || req->newptr == NULL)
		return (error);
	if (v != 1)
		return (EINVAL);
	return (xa_start(sc));
}

static int
xa_sysctl_status(SYSCTL_HANDLER_ARGS)
{
	struct xa_softc *sc = arg1;
	struct sbuf sb;
	uint32_t hs = 0, i;
	int error;

	sbuf_new_for_sysctl(&sb, NULL, 4096, req);
	if (sc->fmap_ok)
		hs = xa_ctrl_read(sc, XA_HS_OFFSET);
	sbuf_printf(&sb, "build=%s started=%d fmap_ok=%d hs_ok=%d heartbeat=%d hb_count=%ju "
	    "last_err=%d cookie=%#x fmap_version=%u fmap_magic=%#x hs_found=%#x hs_set=%#x "
	    "hs_now=%#x bar0=%#jx bar2=%#jx bar4=%#jx ctrl_off=%#jx\n", XA_BUILD, sc->started,
	    sc->fmap_ok, sc->hs_ok, sc->hb_on, (uintmax_t)sc->hb_count, sc->last_err, sc->cookie,
	    sc->fmap_version, sc->fmap_magic, sc->hs_first, sc->hs_set, hs,
	    (uintmax_t)rman_get_size(sc->bar0), (uintmax_t)sc->bar2_len,
	    sc->bar4 != NULL ? (uintmax_t)rman_get_size(sc->bar4) : (uintmax_t)0,
	    (uintmax_t)sc->ctrl_off);
	sbuf_printf(&sb, "mvmgmt: stage=%d err=%d published=%d poll=%d link_up=%d pattern=%#x",
	    sc->mg_stage, sc->mg_err, sc->mg_published, sc->mg_poll_on, sc->mg_link_up,
	    sc->mg_pattern);
	if (sc->mg_off != 0)
		sbuf_printf(&sb, " pattern_now=%#x arm_now=%#x", xa_mg_read(sc, XA_MG_PATTERN),
		    xa_mg_read(sc, XA_MG_ARM));
	if (sc->mg_published)
		sbuf_printf(&sb, " rx_prod=%u rx_cons=%u tx_prod=%u tx_cons=%u rx_pkts=%ju "
		    "tx_pkts=%ju rx_drop=%ju tx_drop=%ju", sc->mg_rx.ctrl->prod_idx,
		    sc->mg_rx.ctrl->cons_idx, sc->mg_tx.ctrl->prod_idx, sc->mg_tx.ctrl->cons_idx,
		    (uintmax_t)sc->mg_rx_pkts, (uintmax_t)sc->mg_tx_pkts,
		    (uintmax_t)sc->mg_rx_drop, (uintmax_t)sc->mg_tx_drop);
	sbuf_printf(&sb, "\n");
	sbuf_printf(&sb, "datapath: stage=%d err=%d (%s) giu_ready=%d giu_link=%d keepalives=%ju "
	    "buf_sz=%u queues=%u enabled=%d nwa_ready=%d ports=%u rx=%ju rx_notag=%ju rx_down=%ju "
	    "rx_badcookie=%ju tx=%ju tx_drop=%ju\n", sc->dp_stage, sc->dp_err, sc->dp_what,
	    sc->giu_ready, sc->giu_link_up, (uintmax_t)sc->ka_count, sc->dq_buf_sz, sc->dq_nq,
	    sc->dq_enabled, sc->nwa_ready, sc->nports, (uintmax_t)sc->rx_total,
	    (uintmax_t)sc->rx_notag, (uintmax_t)sc->rx_down, (uintmax_t)sc->rx_badcookie,
	    (uintmax_t)sc->tx_total, (uintmax_t)sc->tx_drop);
	sbuf_printf(&sb, "boot_hold=%d ", sc->hook_on);
	sbuf_printf(&sb, "rpc: ready=%d failed=%d platform_read=%d len=%u\n", sc->rpc_ready,
	    sc->rpc_failed, sc->fp_pi_ret, sc->fp_pi_len);
	sbuf_printf(&sb, "fp: enable=%d active=%d cfg=0x%x ret=%d/%d/%d live_uid=%d rx_meta=%ju "
	    "rx_flow=%ju last_flow=%u\n", xa_fp_enable, sc->fp_active,
	    sc->fp_cfg_sent, sc->fp_ret[0], sc->fp_ret[1], sc->fp_ret[2], sc->fp_rc_luid,
	    (uintmax_t)sc->fp_rx_meta, (uintmax_t)sc->fp_rx_flow, sc->fp_rx_last_flow & 0x1ffffff);
	sbuf_printf(&sb, "fp_prog: max_flows=%d tagged=%ju tx_echo=%ju nhop=%u(%d) create=%u(%d) "
	    "mflow=%u(%d) reclaim=%u(%d) err=%u no_ws=%ju npu_frames=%ju\n", xa_fp_max_flows,
	    (uintmax_t)sc->fp_tagged,
	    (uintmax_t)sc->fp_tx_echo, sc->fp_n_nhop, sc->fp_rc_nhop, sc->fp_n_create,
	    sc->fp_rc_create, sc->fp_n_mflow, sc->fp_rc_mflow, sc->fp_n_reclaim, sc->fp_rc_reclaim,
	    sc->fp_n_err, (uintmax_t)sc->fp_no_ws, (uintmax_t)sc->fp_npu_frames);
	for (i = 0; i < XA_FP_SLOTS; i++) {
		const struct xa_fp_slot *s = &sc->fp_slot[i];

		if (!s->used)
			continue;
		sbuf_printf(&sb, "fp_conn%u: rev=%u created=%d dead=%d proto=%u dirs=%d%d ws=%d:%u/%d:%u "
		    "prog=0x%08x/0x%08x lif=%u/%u seen=%us\n", i, s->rev, s->created, s->dead,
		    s->in[0].proto, s->have[0], s->have[1], s->ws_ok[0], s->ws[0], s->ws_ok[1], s->ws[1],
		    s->d[0].prog, s->d[1].prog,
		    s->d[0].lif, s->d[1].lif, (u_int)(ticks - s->t_seen) / (u_int)hz);
	}
	for (i = 0; sc->dq_enabled && i < sc->dq_nq; i++)
		sbuf_printf(&sb, "rxq%u: rx prod=%u cons=%u bp prod=%u cons=%u pkts=%ju\n", i,
		    xa_idx_read(sc, sc->dq_q[i].idx_rx), xa_idx_read(sc, sc->dq_q[i].idx_rx + 1),
		    xa_idx_read(sc, sc->dq_q[i].idx_bp), xa_idx_read(sc, sc->dq_q[i].idx_bp + 1),
		    (uintmax_t)sc->dq_q[i].rx_pkts);
	if (sc->dq_enabled)
		sbuf_printf(&sb, "txq: prod=%u cons=%u\n", xa_idx_read(sc, XA_DQ_IDX_TX_PROD),
		    xa_idx_read(sc, XA_DQ_IDX_TX_PROD + 1));
	for (i = 0; i < sc->nports; i++) {
		char label[16];

		xa_port_label(sc->port[i].tag, label, sizeof(label));
		sbuf_printf(&sb, "%s: tag=%#x %s %s open=%d promisc=%d link=%d lif=%d(%d/%d)\n",
		    if_name(sc->port[i].ifp), sc->port[i].tag, label,
		    XA_NWA_PORT_IS_EXT(sc->port[i].flags) ? "ext" : "int", sc->port[i].hw_open,
		    sc->port[i].hw_promisc, sc->port[i].link, sc->port[i].lif_added,
		    sc->port[i].lif_ret, sc->port[i].pp_ret);
	}
	for (i = 0; sc->fmap_ok && i < XA_FMAP_ENTRIES; i++)
		sbuf_printf(&sb, "facility %u: BAR%d type=%u offset=%#x size=%#x\n", i,
		    sc->fmap[i].bar != 0 ? 2 : 0, sc->fmap[i].type, sc->fmap[i].offset,
		    sc->fmap[i].size);
	error = sbuf_finish(&sb);
	sbuf_delete(&sb);
	return (error);
}

static int
xa_probe(device_t dev)
{
	if (pci_get_vendor(dev) != XA_VENDOR_ID || pci_get_device(dev) != XA_DEVICE_ID)
		return (ENXIO);
	device_set_desc(dev, "XGS Armada PCIe endpoint");
	return (BUS_PROBE_DEFAULT);
}

static int
xa_detach(device_t dev)
{
	struct xa_softc *sc = device_get_softc(dev);

	/*
	 * Once the ring addresses are published the NPU writes to that memory whenever it likes,
	 * and there is no command that takes them back. So the driver stays until power-off.
	 */
	if (sc->mg_published || sc->giu_published || sc->rpc_ready) {
		device_printf(dev, "the NPU holds this driver's rings; it stays loaded until "
		    "power-off\n");
		return (EBUSY);
	}
	sc->stopping = true;
	if (sc->tq != NULL) {
		taskqueue_drain(sc->tq, &sc->mg_init_task);
		taskqueue_drain_timeout(sc->tq, &sc->mg_poll_task);
		taskqueue_drain_timeout(sc->tq, &sc->dp_poll_task);
		taskqueue_free(sc->tq);
		sc->tq = NULL;
	}
	if (sc->ctq != NULL) {
		taskqueue_drain(sc->ctq, &sc->dp_init_task);
		taskqueue_drain(sc->ctq, &sc->port_task);
		taskqueue_drain_timeout(sc->ctq, &sc->link_task);
		taskqueue_drain_timeout(sc->ctq, &sc->fp_task);
		taskqueue_free(sc->ctq);
		sc->ctq = NULL;
	}
	xa_dq_free(sc);
	xa_dma_free(&sc->giu_notif);
	xa_dma_free(&sc->giu_cmd);
	xa_dma_free(&sc->rpc_buf[0]);
	xa_dma_free(&sc->rpc_buf[1]);
	if (mtx_initialized(&sc->dq_tx_lock)) {
		mtx_destroy(&sc->dq_tx_lock);
		mtx_destroy(&sc->fp_lock);
		sx_destroy(&sc->mgmt_lock);
		sx_destroy(&sc->rpc_lock);
	}
	if (sc->mg_ifp != NULL) {
		ether_ifdetach(sc->mg_ifp);
		if_free(sc->mg_ifp);
		sc->mg_ifp = NULL;
	}
	xa_mg_free_ring(&sc->mg_tx);
	xa_mg_free_ring(&sc->mg_rx);
	if (mtx_initialized(&sc->mg_tx_lock))
		mtx_destroy(&sc->mg_tx_lock);
	if (mtx_initialized(&sc->lock)) {
		mtx_lock(&sc->lock);
		sc->hb_on = false;
		mtx_unlock(&sc->lock);
		callout_drain(&sc->hb);
		mtx_destroy(&sc->lock);
	}
	if (sc->bar4 != NULL)
		bus_release_resource(dev, SYS_RES_MEMORY, sc->rid4, sc->bar4);
	if (sc->bar2 != NULL)
		bus_release_resource(dev, SYS_RES_MEMORY, sc->rid2, sc->bar2);
	if (sc->bar0 != NULL)
		bus_release_resource(dev, SYS_RES_MEMORY, sc->rid0, sc->bar0);
	return (0);
}

static int
xa_attach(device_t dev)
{
	struct xa_softc *sc = device_get_softc(dev);

	sc->dev = dev;
	/* An endpoint held in reset reads all ones; reading its BARs then can hang the host. */
	if (pci_read_config(dev, PCIR_VENDOR, 2) == 0xffff) {
		device_printf(dev, "device not responding, not attached\n");
		return (ENXIO);
	}
	device_printf(dev, "xgs_armada build %s\n", XA_BUILD);
	mtx_init(&sc->lock, "xgs_armada", NULL, MTX_DEF);
	callout_init_mtx(&sc->hb, &sc->lock, 0);
	mtx_init(&sc->mg_tx_lock, "xgs_armada mvmgmt tx", NULL, MTX_DEF);
	sc->tq = taskqueue_create("xgs_armada", M_WAITOK, taskqueue_thread_enqueue, &sc->tq);
	taskqueue_start_threads(&sc->tq, 1, PI_NET, "%s", device_get_nameunit(dev));
	TASK_INIT(&sc->mg_init_task, 0, xa_mg_init, sc);
	TIMEOUT_TASK_INIT(sc->tq, &sc->mg_poll_task, 0, xa_mg_poll, sc);
	TIMEOUT_TASK_INIT(sc->tq, &sc->dp_poll_task, 0, xa_dp_poll, sc);
	mtx_init(&sc->dq_tx_lock, "xgs_armada tx", NULL, MTX_DEF);
	mtx_init(&sc->fp_lock, "xgs_armada fp", NULL, MTX_DEF);
	sx_init(&sc->mgmt_lock, "xgs_armada mgmt");
	sx_init(&sc->rpc_lock, "xgs_armada rpc");
	sc->ctq = taskqueue_create("xgs_armada_ctl", M_WAITOK, taskqueue_thread_enqueue, &sc->ctq);
	taskqueue_start_threads(&sc->ctq, 1, PWAIT, "%s ctl", device_get_nameunit(dev));
	TASK_INIT(&sc->dp_init_task, 0, xa_dp_init, sc);
	TASK_INIT(&sc->port_task, 0, xa_port_sync, sc);
	TIMEOUT_TASK_INIT(sc->ctq, &sc->link_task, 0, xa_link_poll, sc);
	TIMEOUT_TASK_INIT(sc->ctq, &sc->fp_task, 0, xa_fp_work, sc);

	pci_enable_busmaster(dev);
	sc->rid0 = PCIR_BAR(0);
	sc->bar0 = bus_alloc_resource_any(dev, SYS_RES_MEMORY, &sc->rid0, RF_ACTIVE);
	sc->rid2 = PCIR_BAR(2);
	sc->bar2 = bus_alloc_resource_any(dev, SYS_RES_MEMORY, &sc->rid2, RF_ACTIVE);
	sc->rid4 = PCIR_BAR(4);
	sc->bar4 = bus_alloc_resource_any(dev, SYS_RES_MEMORY, &sc->rid4, RF_ACTIVE);
	if (sc->bar0 == NULL || sc->bar2 == NULL) {
		device_printf(dev, "cannot map BAR0 or BAR2\n");
		xa_detach(dev);
		return (ENXIO);
	}
	sc->bar2_len = rman_get_size(sc->bar2);
	device_printf(dev, "BAR0 %#jx len %#jx, BAR2 %#jx len %#jx, BAR4 %s\n",
	    (uintmax_t)rman_get_start(sc->bar0), (uintmax_t)rman_get_size(sc->bar0),
	    (uintmax_t)rman_get_start(sc->bar2), (uintmax_t)sc->bar2_len,
	    sc->bar4 != NULL ? "mapped" : "not mapped");

	SYSCTL_ADD_PROC(device_get_sysctl_ctx(dev), SYSCTL_CHILDREN(device_get_sysctl_tree(dev)),
	    OID_AUTO, "status", CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_MPSAFE, sc, 0,
	    xa_sysctl_status, "A", "driver state, handshake word and facility map");
	SYSCTL_ADD_PROC(device_get_sysctl_ctx(dev), SYSCTL_CHILDREN(device_get_sysctl_tree(dev)),
	    OID_AUTO, "start", CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_MPSAFE, sc, 0,
	    xa_sysctl_start, "I", "write 1 to read the facility map and do the handshake");

	if (cold && xa_autostart != 0 && xa_boot_hold_s > 0) {
		sc->hook.ich_func = xa_hold_noop;
		sc->hook.ich_arg = sc;
		sc->hook_start = ticks;
		if (config_intrhook_establish(&sc->hook) == 0)
			sc->hook_on = true;
	}
	/* The handshake is one-shot on the endpoint: a second one needs a full power-off and on. */
	if (xa_autostart != 0 && xa_start(sc) != 0)
		xa_hold_release(sc, "start failed");
	return (0);
}

static device_method_t xa_methods[] = {
	DEVMETHOD(device_probe,		xa_probe),
	DEVMETHOD(device_attach,	xa_attach),
	DEVMETHOD(device_detach,	xa_detach),
	DEVMETHOD_END
};

static driver_t xa_driver = {
	"xgs_armada",
	xa_methods,
	sizeof(struct xa_softc)
};

DRIVER_MODULE(xgs_armada, pci, xa_driver, 0, 0);
MODULE_DEPEND(xgs_armada, pci, 1, 1, 1);
MODULE_VERSION(xgs_armada, 1);
