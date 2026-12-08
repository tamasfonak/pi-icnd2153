# Tapasztalatok

Mit tanultunk, amíg a 128×128-as ICND2153-as panel tisztán működött Raspberry Pi 3B+-ról.
A megállapítások a valódi panelen látottakon alapulnak; ahol csak feltevés van, azt
külön jelzem.

## A felállás

- Panel: `P1.875(1515)128X128-32S-F1.0`, két HUB75 bemenet, mindkettő egy 128×64-es
  fél, 1/32-es pásztázással.
- Oszlopmeghajtó: ICND2153AP (S-PWM, saját képmemóriával; az FM6353 / ICN2053 család
  tagja). Sormeghajtó: MV5566P, shift-regiszteres.
- Raspberry Pi 3B+, 64 bites Raspberry Pi OS (Bookworm), Acme Systems HAT-A3
  (Active-3) adapter `regular` lábkiosztással. TOP = 0. lánc, MIDDLE = 1. lánc.
- Táp: Mean Well 5 V / 4 A, közös a Pi-nek és a panelnek, rövid szalagkábelek.
- A kép elforgatása megfelel a fork `Remap:128,128|64,0w|0,0w` leképezésének: a
  látható (vx, vy) pont lánca `vx >= 64 ? 0 : 1`, panelsora `vx & 63`, oszlopa
  `127 - vy`. A látható vízszintes irány tehát a panel pásztázási sorainak iránya.

## Hogyan beszél a chip

- A szürkeárnyalat-órajel (GCLK) az OE lábon megy. Soronként 138 impulzus kell:
  128 a PWM-hez, 10 a sorváltáshoz.
- A fényerő 14 bites, 16 bites szavakban, a legnagyobb helyiértékkel kezdve. **A felső
  két bitnek 0-nak kell lennie.**
- A parancsokat az dönti el, hány CLK impulzus alatt magas a LAT: 1 = adat beírása,
  2/4/6/8/10 = az 1–5. regiszter, 3 = VSYNC (képváltás), 12 = kimenetek
  engedélyezése, 14 = előkészítés.
- Feltöltési sorrend: pásztázási sor → csatorna 0..15 → chip 0..7.
- A fényerő alsó 7 bitjét a chip 128 pásztázási menetre osztja szét; a VSYNC ezt a
  ciklust újraindítja.

## A hibák és az okuk

| Tünet | Ok | Megoldás |
|---|---|---|
| Kósza pöttyök kb. 78 % fényerő felett | A fork a fényerőértéket balra igazította, így a tiltott felső két bitbe is került adat | Az érték jobbra igazítva, a felső két bit mindig 0 |
| Villódzás, felvillanó csíkok (kis fényerőn a legrosszabb) | A szoftverből kiadott GCLK-t a Linux megszakításai megakasztották (kb. 2500 megállás másodpercenként az elkülönített magon is: USB-vezérlő kb. 2300, időzítő 250). Ilyenkor az éppen világító sor tovább ég | A GCLK-t és a sorváltást a Pi hardvere adja ki (PWM + DMA), processzor nélkül |
| Szellemkép a világító pontok mellett | A fork alap regiszterkészlete (1-es) nem illik ehhez a panelhez | A fork katalógusának 2-es készlete (`-g 2`, ez az alap) |
| Halvány felületek villogása mozgó képnél | Minden képváltás (VSYNC) újraindítja a chip 128 menetes ciklusát, így az alsó 7 bit egyenetlenül jelenik meg | `-q 7`: csak azok a szintek, amelyeket minden menet egyformán mutat (színenként 128 szint marad) |
| Halvány utánhúzás vékony szöveg mellett, csak folyamatosan változó, sötét hátterű képen | A VSYNC utáni első sor a forkból átvett 78 impulzussal rövidebb volt a többinél | Az első sor is teljes, 138 impulzus (`-f 138`, ez az alap). A 110 és a 128 nem volt jó |
| Ritka felvillanás PICO-8 alatt | A képernyőfelvétel néha félig kirajzolt képet kap el | Nincs megoldva; álló képnél nem jelentkezik |
| Két hiányzó pont az egyik sarokban | Fizikailag sérült LED-ek | Nem szoftverhiba |

## A hardveres órajel

- A GPIO18 (OE) a Pi PWM0 kimenete, soros (serializer) üzemmódban: 32 bites szavakat
  léptet ki, a `0xAAAAAAAA` szó 16 impulzus. Forrás a PLLD (500 MHz), 32-es osztóval
  7,81 MHz-es GCLK adódik.
- A PWM-et a 10-es DMA csatorna eteti egy körbeérő vezérlőblokk-láncból. Ugyanez a
  lánc írja a GPIO regisztereket a sorváltó impulzushoz (A láb, a 0. sorra
  visszalépéskor A és C együtt), tehát a sorváltás is pontosan időzített.
- A VSYNC-hez a láncnak van egy második példánya, amelyben a visszalépési szünetben
  a LAT három CLK idejére magas. A program egy feltöltés után egyszer ezen a
  példányon vezeti át a pásztázást; a példány első blokkja maga állítja vissza a
  rendes láncot, így biztosan csak egyszer fut le.
- A DMA memóriát a VideoCore-tól kell kérni (`/dev/vcio`), és gyorsítótár nélkül
  leképezni. Az első változat „Bus error"-ral állt le, amíg a mutatók nem lettek
  `volatile`-ok.
- A PWM belső sora késlelteti az órajelet a GPIO írásokhoz képest; ezt a `-L`
  kapcsoló egyenlíti ki. 60-as fényerőig a 0..7 értékek mindegyike egyformán jó
  képet adott, az alap 3. 100-as fényerőn nincs külön ellenőrizve.
- Eredmény: sor 26,6 µs, egy teljes pásztázás 852 µs (1174 menet másodpercenként).
- A beépített hangot ki kell kapcsolni (`dtparam=audio=off`), mert ugyanezt a PWM
  egységet használná.

## Ami nem segített

- Processzormag elkülönítése és a megszakítások átirányítása a rendszerindítási
  paraméterekkel (`isolcpus`, `nohz_full`, `rcu_nocbs`, `irqaffinity`, `idle=poll`):
  a Pi kernele az USB megszakításait így is minden magra kiosztja. A hardveres
  órajel mellett ezekre nincs szükség, kivehetők a `cmdline.txt`-ből.
- Az USB-vezérlő cseréje (`dtoverlay=dwc2`): a megakadások száma nem csökkent
  érdemben. Ez is kivehető.
- A frissítési sebesség korlátozása és a sorok ismétlése a forkban: lassabb lett a
  kép, de a villódzás maradt.
- Tápellátás, kábelezés: nem ez volt a hiba.
- A PICO-8 hátterének „színkorrekciója": téves feltevésre épült, a panel jól mutatta
  a színt. Visszavonva.
- Sűrűbb képernyőfelvétel (90 kép/s) és „csak a kétszer látott kép jelenjen meg"
  szűrő a felvillanások ellen: alapértékként elrontotta a képet (az ffmpeg
  ismétlésekkel árasztotta el a csövet), ezért kikerült a szkriptből. A meghajtó
  `-e` kapcsolója megmaradt.
- Billentyűzet-továbbító segédprogram (`xkeys`): gépelés közben pöttyök villantak
  fel, és a kép néhány ponttal elcsúszott. Az ok nem derült ki; a program kikerült a
  repóból (a git előzményekben megvan).
- Kevesebb feltöltés képenként (`-u 1`) és ritkább frissítés (`FPS=5`): az
  utánhúzáson nem változtatott.

## Beállítások, amelyek beváltak

| Mire | Érték |
|---|---|
| Regiszterkészlet | 2 (jó volt még az 1 és az 5) |
| Első sor a VSYNC után | 138 impulzus |
| Mozgó kép (PICO-8) | `-q 7` |
| Fényerő | 30 felett álló képen tökéletes; 50 az alap. Nagyobb fényerőn a maradék utánhúzás jobban látszik |
| Terminál betűje | 5x8 (25×16 karakter), félkövér rajzolás kikapcsolva, különben elmosódik |

## Ami nyitva maradt

- Folyamatosan változó, sötét hátterű képen vékony szöveg mellett maradt egy kevés
  utánhúzás, és a két panelfél határánál néha halvány pontsor látszik. Álló képen
  egyik sincs. Feltevés: a VSYNC környéki szünet alatt egy sor rövid ideig rossz
  adattal világít.
- 30-as fényerő alatt a halvány részek álló képen is enyhén villognak. Ez a chip
  működéséből adódik; az ESP32-es meghajtó ilyenkor a kisebb LED-áramú tartományt
  használja, ezt itt nem próbáltuk ki.
- A PICO-8 alatti ritka felvillanás (lásd fent).
- Billentyűzet a panelen futó programokhoz, hang, valódi PICO-8 terminál.

## Munkamódszer

A meghajtót olyan írta, aki nem fért hozzá a hardverhez: minden változat a panelen
látottak (szöveges leírás, fotó, videó) alapján készült. Ami ebből tanulság:

- Egyszerre egy dolgot érdemes változtatni, és kapcsolóval, nem alapértékként. Alap
  csak abból legyen, amit a panelen már jónak láttunk.
- A meghajtó saját tesztképei (`-p 0..4`) és a kis tesztkártyák (`test.p8`,
  `text.p8`) gyorsan szétválasztják, hogy a hiba a meghajtóban, a képforrásban vagy
  a kép tartalmában van-e.
- Lassított videó és fotó sokat segít, de a kamera a színeket és a halvány
  szellemképet torzítja; a szabad szemmel látott kép a mérvadó.

## Források

- kingdo9/rpi-rgb-led-matrix_pwm_experiment (FM6353 profil, regiszterkatalógus), a
  hzeller/rpi-rgb-led-matrix forkja
- board707/DMD_STM32
- n0cturnality/ESP32-ICND2153-Panel
- rpi_ws281x és pigpio (a PWM + DMA módszer)
