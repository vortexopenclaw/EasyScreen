# Notes that could go to AegisX86/UnidenR8wlink (PROTOCOL.md "Known unknowns")

Observed on an R8W and an R4W with this firmware (December 2026), unless marked as coming from R/Tach.

- **Settings writes work on hardware:** `BTreqSETC:<index>=<value>` on the command characteristic. Verified:
  `BTreqSETC:53=5` turned the R8W's frame colour red. Responses on 5987b4ef-...: `RDrespACK`, `RDrptSETC`; other reports
  seen: `RDrptDURL:https://...`, `RDrptWIAP:<AP name>`, `BTdnSDSTR:1`.
- **0x2901 descriptors** only say `Data_1` .. `Data_5`; they don't name the characteristics.
- **Real laser packet** (R8W laser test): `1,01,LASER,8,0,1,0,1&0&0&0`. Direction field is `0` (not F/S/R), alert_id is
  `01` (not always `00`), field 5 = gun ID 1. Parsers that require F/S/R reject it.
- **raw_signal goes well above 41:** a strong Ka 34.676 read 133-159 while strength was 8/8, and direction moved S -> R.
- **Telemetry without a GPS fix:** `11.9&0&0,0,0,D&0&4&C&N`: GPS status `D` = no fix (placeholders 0,0,0). Field 5 is
  `C` on the R8W, `D` on an R4W; field 6 seen as `N`, `D`, `B`.
- **R4W** uses the same GATT and payloads as the R8W.
- **Advertising:** bonded R8W: `02 01 06 | 02 ff 00 | 07 09 "R8W@xx" | 02 ff 00` (`xx` = two hex digits that differ per unit). Device Information Model Number is a
  module ID (`WBM0...`); the model is the first field of the firmware revision (`R8W/NA/...`).
- **Pairing refusal** when not in BT Pairing mode shows as SMP error 0x509 ("repeated attempts").
- **Lock-out command** (from R/Tach): `BTreqMMEM:1,<f>` / `BTreqMMEM:0,<f>` where `<f>` is the frequency with the dot
  removed and the last digit dropped ("24.1500" -> "24150"), +5000 for MRCD. Not yet sent to hardware by us.
- **R/Tach only lists names whose part before '@' is a known model** (observed: `R8W@Display` is listed, `Uniden Display` is not).
