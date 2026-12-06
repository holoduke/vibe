// WRITTEN BY tools/foliage/make_heath_cards.py - do not edit. The cut (cover) at which a mip of the heath's cards
// (assets/foliage/heath_cards.png) leaves as much of the card standing as the full picture cut at one half:
// heather 0.253 of the card, the plume 0.256. Index = the mip (0 .. 7); scatter.frag parts 11 / 12.
const float kHeathCutHeather[8] = float[8](0.500, 0.500, 0.500, 0.500, 0.500, 0.486, 0.415, 0.324);
const float kHeathCutPlume[8]   = float[8](0.500, 0.485, 0.459, 0.450, 0.425, 0.404, 0.376, 0.269);
