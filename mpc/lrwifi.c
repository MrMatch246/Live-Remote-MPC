/* lrwifi: the MPC's Wi-Fi power saving (no iw on the MPC). With power saving on, the access point holds packets for
 * the sleeping client and hands them over once per beacon (~100 ms): audio arrives in bursts and needs a big buffer.
 *   lrwifi            show the state of wlan0
 *   lrwifi on | off   switch it (until the next reboot)
 *   lrwifi info       the state and the channel's frequency
 * nl80211 over generic netlink, by hand. */
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int sk;
static char buf[8192];
static int add_attr(char *p, int type, const void *data, int len) {
    struct nlattr *a = (struct nlattr *)p; a->nla_type = (uint16_t)type; a->nla_len = (uint16_t)(NLA_HDRLEN + len);
    memcpy(p + NLA_HDRLEN, data, (size_t)len);
    return NLA_ALIGN(a->nla_len);
}
static int request(int family, int cmd, const char *attrs, int alen) {   /* send, return the reply's length in buf */
    char msg[512]; struct nlmsghdr *h = (struct nlmsghdr *)msg; struct genlmsghdr *g = (struct genlmsghdr *)NLMSG_DATA(h);
    memset(msg, 0, sizeof msg);
    static uint32_t seq; seq++;
    h->nlmsg_type = (uint16_t)family; h->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK; h->nlmsg_seq = seq;
    g->cmd = (uint8_t)cmd; g->version = 1;
    memcpy((char *)g + GENL_HDRLEN, attrs, (size_t)alen);
    h->nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN + alen);
    if (send(sk, msg, h->nlmsg_len, 0) < 0) { perror("send"); return -1; }
    for (int tries = 0; tries < 8; tries++) {   /* skip what still belongs to an earlier request (its ACK) */
        int n = (int)recv(sk, buf, sizeof buf, 0);
        if (n <= 0) return n;
        if (((struct nlmsghdr *)buf)->nlmsg_seq == seq) return n;
    }
    return -1;
}
static const struct nlattr *find(int len, int type) {   /* an attribute in the first reply message */
    struct nlmsghdr *h = (struct nlmsghdr *)buf;
    if (len <= 0 || !NLMSG_OK(h, (unsigned)len)) return NULL;
    if (getenv("LRWIFI_DEBUG")) fprintf(stderr, "reply len %d type %d msglen %u err %d\n", len, h->nlmsg_type, h->nlmsg_len,
                                        h->nlmsg_type == NLMSG_ERROR ? ((struct nlmsgerr *)NLMSG_DATA(h))->error : 0);
    if (h->nlmsg_type == NLMSG_ERROR) { int e = ((struct nlmsgerr *)NLMSG_DATA(h))->error; if (e) fprintf(stderr, "netlink error %d\n", e); return NULL; }
    char *p = (char *)NLMSG_DATA(h) + GENL_HDRLEN; int rem = (int)h->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
    while (rem >= NLA_HDRLEN) {
        struct nlattr *a = (struct nlattr *)p;
        if ((a->nla_type & NLA_TYPE_MASK) == type) return a;
        rem -= NLA_ALIGN(a->nla_len); p += NLA_ALIGN(a->nla_len);
    }
    return NULL;
}
int main(int argc, char **argv) {
    sk = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
    struct sockaddr_nl a = {0}; a.nl_family = AF_NETLINK;
    if (sk < 0 || bind(sk, (struct sockaddr *)&a, sizeof a)) { perror("netlink"); return 1; }
    char at[256]; int al = add_attr(at, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
    const struct nlattr *fa = find(request(GENL_ID_CTRL, CTRL_CMD_GETFAMILY, at, al), CTRL_ATTR_FAMILY_ID);
    if (!fa) { fprintf(stderr, "no nl80211\n"); return 1; }
    int family = *(uint16_t *)((char *)fa + NLA_HDRLEN);
    uint32_t ifi = if_nametoindex("wlan0");
    if (!ifi) { fprintf(stderr, "no wlan0\n"); return 1; }
    if (argc > 1 && strcmp(argv[1], "info")) {
        uint32_t ps = !strcmp(argv[1], "on") ? NL80211_PS_ENABLED : NL80211_PS_DISABLED;
        al = add_attr(at, NL80211_ATTR_IFINDEX, &ifi, 4); al += add_attr(at + al, NL80211_ATTR_PS_STATE, &ps, 4);
        int n = request(family, NL80211_CMD_SET_POWER_SAVE, at, al);
        struct nlmsghdr *h = (struct nlmsghdr *)buf;
        if (n > 0 && h->nlmsg_type == NLMSG_ERROR && ((struct nlmsgerr *)NLMSG_DATA(h))->error) { fprintf(stderr, "set failed: %d\n", ((struct nlmsgerr *)NLMSG_DATA(h))->error); return 1; }
    }
    al = add_attr(at, NL80211_ATTR_IFINDEX, &ifi, 4);
    const struct nlattr *st = find(request(family, NL80211_CMD_GET_POWER_SAVE, at, al), NL80211_ATTR_PS_STATE);
    if (!st) { fprintf(stderr, "cannot read the state\n"); return 1; }
    printf("wlan0 power saving: %s\n", *(uint32_t *)((char *)st + NLA_HDRLEN) ? "on" : "off");
    if (argc > 1 && !strcmp(argv[1], "info")) {   /* the channel the MPC is on (2.4 or 5 GHz) */
        al = add_attr(at, NL80211_ATTR_IFINDEX, &ifi, 4);
        const struct nlattr *fr = find(request(family, NL80211_CMD_GET_INTERFACE, at, al), NL80211_ATTR_WIPHY_FREQ);
        if (fr) printf("wlan0 frequency: %u MHz\n", *(uint32_t *)((char *)fr + NLA_HDRLEN));
        else printf("wlan0 frequency: not reported\n");
    }
    return 0;
}
