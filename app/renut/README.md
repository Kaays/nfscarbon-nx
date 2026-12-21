# The deko3d renderer (work in progress, `deko3d` branch)

The base renderer of [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base)
(ChanseyIsTheBest, GPL-3.0) as [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) 2.0.0 carries it, for
Need for Speed: Carbon (`docs/deko3d-port.md`). Nothing here is built yet.

- `renut_engine/`: the renderer (`gpu/`, `perf/`, `display_sync`). `gpu/d3d/d3d_carbon.h` is Carbon's device layout,
  chosen by `NFSCARBON_MOTOR`; the rest is the base's code unchanged so far.
- `cpu/`, `me/`, `profiler/`, `banjo_switch_default.h`: the few headers of the base's app the renderer includes.

It lives outside `app/src` on purpose: its sources name other games' functions (`sub_8...`, in comments and in hooks
that `KATAMARI_RENUT_HOOKS` turns off), and `tools/direct_calls.py` treats every such name in `app/src` and
`app/renderer` as a Carbon hook. Carbon's hooks for it will be in `app/src` with Carbon's addresses.
