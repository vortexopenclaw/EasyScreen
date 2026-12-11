# Setup guide (no technical knowledge needed)

## What you need

- A **Uniden radar detector** that works with the R/Tach app: R4, R4W, R8, R8W, R9 or R9W. The R8W and R4W have been
  tested; the R9 and R9W have not been tested yet.
- **One display board**, either of these:
  - **LilyGO T4-S3** (2.41" AMOLED, the sharper and brighter screen). Sold by LilyGO's official store and by the usual
    online electronics shops. Search for "LilyGO T4-S3 2.41 AMOLED".
  - **"Cheap Yellow Display" (CYD)**, model **ESP32-2432S028R** (2.8" touch screen, lower cost). Sold by many online
    shops. Search for "ESP32-2432S028R".
- A **USB cable** that carries data, not only power, to install the software once from a computer.
- A **USB power source in the car** for the display, like a USB port or a 12 V USB adapter.
- Optional: your phone with the **Uniden R/Tach** app.

## How it connects

The detector can only talk to **one** Bluetooth device at a time, so the display sits in the middle:

```
  Detector  <---- Bluetooth ---->  Display  <---- Bluetooth ---->  Phone (R/Tach)
```

- The **display** connects to the **detector**.
- The **phone** connects to the **display**, not to the detector. Only phones you paired with the display can connect
  (see step 5).
- **Don't connect your phone straight to the detector.** If the phone holds the detector's single connection, the
  display can't connect, and it shows "Searching".

## Step by step

Pairing happens in this order: **detector to display first, then the phone to the display.** Don't pair the phone
with the detector itself.

1. **Install the software on the display** (one time). Follow "How to install" in the [README](../README.md): open the
   installer page in Chrome or Edge, plug in the display, and click **Flash to display**.
2. **Free the detector.** If your phone has been connecting to the detector, close R/Tach and turn Bluetooth off on the
   phone for now, so it doesn't grab the detector first. If the detector shows up in the phone's Bluetooth list, remove
   it there.
3. **Put the detector in Bluetooth pairing mode.** It's in the detector's menu under **BT Pairing** (on the R8W:
   press MENU, choose BT Pairing, press MENU).
4. **Power the display** from the car's USB port. It finds the detector and pairs by itself. The top of the screen
   shows the detector's model when it's linked. You only do this once; after that the display reconnects on its own
   every time the car starts.
5. **Optional: pair your phone with the display.** The display works like the detector here: a phone can only pair
   while the display is in **pairing mode**.
   - The first time (no phone paired yet), pairing mode turns on by itself for 3 minutes after the display starts.
   - Any other time: open the display's menu and tap **Pair phone**. Pairing mode stays on for 2 minutes.
   - While it's on, the top of the screen shows **Pairing mode** and the time left.
   - Turn Bluetooth back on, open R/Tach, choose the entry that ends in **@Display** (for example "R8W@Display"), tap
     **Connect**, then **Pair**. If the phone asks "Pair with R8W@Display?", answer **Pair**. Don't pick the detector's
     own name.
   - When the phone is paired, pairing mode ends and the top of the screen shows a phone icon and **Phone**.
6. **From then on it's automatic.** A paired phone reconnects by itself whenever the display is on and R/Tach is open,
   also after the display restarts. Up to 4 phones can be paired (iPhone or Android). Pairing a fifth phone removes the
   one paired longest ago.

## Switching to a different detector

The display remembers the detector it first paired with and always goes back to it. To use another one (for example
moving the display from an R8W to an R9W):

1. Put the new detector in **BT pairing mode**, and keep the old one switched off or out of range.
2. On the display, open the menu, tap **Detector**, then **Find**.
3. The display restarts and pairs with the first detector it finds. Its Bluetooth name changes to match, e.g.
   "R9W@Display", so pick that entry in R/Tach once.

## What the top of the screen shows

- **Phone** with a phone icon: a paired phone is connected and receiving alerts.
- **No phone**: no phone is connected. The display works on its own.
- **Pairing mode 1:45**: the display accepts a new phone for the time shown.

## If something doesn't work

- **The display keeps saying "Searching":** make sure no phone is connected to the detector (step 2), then put the
  detector in pairing mode again (step 3).
- **R/Tach doesn't show the display:** wait until the display shows the detector's model (it needs to link to the
  detector first), then search again in the app.
- **R/Tach says "Pairing rejected":** the display isn't in pairing mode. Tap **Pair phone** in the display's menu, then
  try again within 2 minutes.
- **A phone that used to work no longer connects:** remove the "@Display" entry from the phone's Bluetooth list, tap
  **Pair phone** on the display, and pair again.
- **Selling the display or giving away a phone:** open the menu, tap **Forget phones**, and confirm. Every phone has to
  pair again; the detector stays paired.
- **I want to use the phone without the display for a while:** open the display's menu and turn **Radar link** off.
  That frees the detector for the phone.
- The **Diagnostics** page in the display's menu shows what the display is doing, which helps when reporting a problem.
