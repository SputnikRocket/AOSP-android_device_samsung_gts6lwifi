# Patches to AOSP

What this tablet needs and can't have from the device tree. After each
`repo sync`, from the top of the AOSP tree:

```bash
device/samsung/gts6lwifi/patches/apply.sh
```

The build stops, and says so, if they are missing ([`Android.mk`](../Android.mk)).

| Patch | Why |
| --- | --- |
| [`netd-bpf-linux-7.3.patch`](packages/modules/Connectivity/netd-bpf-linux-7.3.patch) | Android 17 QPR2 supports kernels up to 6.18, Android 18 also 7.3, which this tablet has. Three of the BPF programs that count and filter the network's traffic exist for 7.3 from Android 18 on only, and without them the tablet restarts at each boot. The four programs that Android has for TCP's congestion feedback (AccECN, for L4S) don't exist for 7.3 at all, not even in Android 18: 7.3 has its own |
