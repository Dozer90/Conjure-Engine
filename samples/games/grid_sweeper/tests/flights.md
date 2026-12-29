# Grid Sweeper flight records

These routes use only visible squares. Columns A to F run left to right, rows 1 to 6 top to bottom.
Read one row at a time. A destination must already be safe before the step. A ping stays on the same
square. Each row gives the reading, charge and cargo **after** the action, then any new marks.

A reading counts all broken neighbours, including the ones already marked. When the count is met,
all remaining neighbours are safe. When the missing count equals the number of unknown neighbours,
all of them are broken. Check earlier readings again after each change.

## Relay

Start at A6. C5 and E3 hold relics. F1 is the dock. Ten steps and two pings spend all 16 charge.

| Action | At | Reading | Charge | Cargo | New information |
|---|---|---:|---:|---:|---|
| Start | A6 | 0 | 16 | 0 | A5 and B6 safe |
| Right | B6 | 1 | 15 | 0 | Either B5 or C6 is broken |
| Ping | B6 | 1 | 12 | 0 | B5 safe, C6 broken |
| Up | B5 | 1 | 11 | 0 | B4 broken |
| Right | C5 | 1 | 10 | 1 | C6 accounts for the break, so C4 and D5 are safe |
| Right | D5 | 2 | 9 | 1 | Two breaks among D4, D6 and E5 |
| Ping | D5 | 2 | 6 | 1 | D4 and D6 broken, E5 safe |
| Right | E5 | 0 | 5 | 1 | E4, E6 and F5 safe |
| Up | E4 | 2 | 4 | 1 | D4 is broken, so F4 is the other break |
| Up | E3 | 0 | 3 | 2 | D3, E2 and F3 safe |
| Right | F3 | 1 | 2 | 2 | F4 accounts for the break, so F2 is safe |
| Up | F2 | 0 | 1 | 2 | |
| Up | F1 | 0 | 0 | 2 | E1 safe. Docked |

**Save one charge.** From B6, replace the first ping and step up with Left, Up, Right.
A5 reads zero and clears B5. The old reading at B6 now marks C6 broken. From B5 follow the same
route to F1. The detour costs three instead of four.

## Spur

Start at C6. Take A4 before F3 to finish near the dock at E1. Thirteen steps and two pings leave one charge.

| Action | At | Reading | Charge | Cargo | New information |
|---|---|---:|---:|---:|---|
| Start | C6 | 0 | 20 | 0 | B6, C5 and D6 safe |
| Up | C5 | 2 | 19 | 0 | Two breaks among B5, C4 and D5 |
| Ping | C5 | 2 | 16 | 0 | B5 and D5 broken, C4 safe |
| Up | C4 | 0 | 15 | 0 | B4, C3 and D4 safe |
| Left | B4 | 2 | 14 | 0 | B3 broken |
| Left | A4 | 0 | 13 | 1 | A3 and A5 safe |
| Right | B4 | 2 | 12 | 1 | |
| Right | C4 | 0 | 11 | 1 | |
| Right | D4 | 1 | 10 | 1 | D5 accounts for the break, so D3 and E4 are safe |
| Right | E4 | 1 | 9 | 1 | One break among E3, E5 and F4 |
| Ping | E4 | 1 | 6 | 1 | E3 and F4 safe, E5 broken |
| Right | F4 | 0 | 5 | 1 | F5 safe |
| Up | F3 | 0 | 4 | 2 | F2 safe |
| Left | E3 | 0 | 3 | 2 | E2 safe |
| Up | E2 | 1 | 2 | 2 | D2 broken |
| Up | E1 | 1 | 1 | 2 | Docked |

## Crossing

Start at C6. Visit A3, D1 and F4, returning to C3 twice. Nineteen steps and four pings spend all 31 charge.

| Action | At | Reading | Charge | Cargo | New information |
|---|---|---:|---:|---:|---|
| Start | C6 | 0 | 31 | 0 | B6, C5 and D6 safe |
| Up | C5 | 1 | 30 | 0 | One break among B5, C4 and D5 |
| Ping | C5 | 1 | 27 | 0 | B5 and C4 safe, D5 broken |
| Up | C4 | 2 | 26 | 0 | Two breaks among B4, C3 and D4 |
| Ping | C4 | 2 | 23 | 0 | B4 and D4 broken, C3 safe |
| Up | C3 | 0 | 22 | 0 | B3, C2 and D3 safe |
| Left | B3 | 2 | 21 | 0 | B2 broken |
| Left | A3 | 1 | 20 | 1 | One break between A2 and A4 |
| Right | B3 | 2 | 19 | 1 | |
| Right | C3 | 0 | 18 | 1 | |
| Up | C2 | 2 | 17 | 1 | B2 is broken. The other break is C1 or D2 |
| Ping | C2 | 2 | 14 | 1 | C1 safe, D2 broken |
| Up | C1 | 0 | 13 | 1 | B1 safe |
| Right | D1 | 1 | 12 | 2 | E1 safe |
| Left | C1 | 0 | 11 | 2 | |
| Down | C2 | 2 | 10 | 2 | |
| Down | C3 | 0 | 9 | 2 | |
| Right | D3 | 2 | 8 | 2 | D2 and D4 account for both breaks, so E3 is safe |
| Right | E3 | 2 | 7 | 2 | Two breaks among E2, E4 and F3 |
| Ping | E3 | 2 | 4 | 2 | E2 and F3 broken, E4 safe |
| Down | E4 | 1 | 3 | 2 | E5 safe |
| Right | F4 | 1 | 2 | 3 | F5 safe |
| Down | F5 | 0 | 1 | 3 | |
| Down | F6 | 1 | 0 | 3 | E6 broken. Docked |

## Other checks

- At A6 in Relay, try Left, Down and Ping. All leave 16 charge. At B6, Up fails until the ping clears B5.
  Trying Right onto the broken C6 or pinging again leaves 12 charge.
- Collect the relic at C5, step left and return. The count stays at one.
- On Relay go right and left seven times, then right. A ping costs more than the one charge left.
  Go left to run out at A6. Restart restores the two relics, the initial marks and 16 charge.
- On Crossing, at the first visit to C3 take Right, Ping, Right, Ping, Down, Down. E5 reads two.
  Ping there to clear F5. Right then Down reaches the dock with seven charge and no relics.
  The flight continues. Up returns to F5 with six charge.
