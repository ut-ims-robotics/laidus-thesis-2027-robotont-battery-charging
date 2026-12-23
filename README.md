# Robotondi akulaadimislahendus

See repositoorium sisaldab Joonatan Laiduse bakalaureusetöö käigus valminud akulaadija prototüüpplaadi projekti ning laadimiskatsete testpüsivara ja mõõtelogisid.

## Sisu

- [`Prototype_PCB/`](Prototype_PCB/) — prototüüpplaadi KiCadi skeem, trükkplaat, kohandatud sümbolid ja jalajäljed ning tootmisfailid.
- [`Robotont_Mainboard/`](Robotont_Mainboard/) — Robotondi põhiplaadi elektroonikaprojekt kindla commit'i külge seotud Git-submodule'ina.
- [`test_firmware_and_logs/attiny88/prototype/`](test_firmware_and_logs/attiny88/prototype/) — prototüüpplaadi ATtiny88 testpüsivara.
- [`test_firmware_and_logs/attiny88/mainboard/`](test_firmware_and_logs/attiny88/mainboard/) — Robotondi põhiplaadi laadimiskatsete ATtiny88 testpüsivara.
- [`test_firmware_and_logs/nano-isp/`](test_firmware_and_logs/nano-isp/) — Arduino Nano programmeerimis- ja logisild; ühendatud ACS711 vooluanduri näit lisatakse ATtiny logireale.
- [`test_firmware_and_logs/logger/`](test_firmware_and_logs/logger/) — Windowsi jadapordi logger, mis kuvab ja salvestab ajatempliga mõõteread.
- [`test_firmware_and_logs/logs/`](test_firmware_and_logs/logs/) — täislaadimiskatsete logid. Failide katsekonfiguratsioonid ja logiväljad on kirjas failis [`KATSETE_LOEND.txt`](test_firmware_and_logs/logs/KATSETE_LOEND.txt).

Põhiplaadi failide kaasamiseks klooni repositoorium käsuga `git clone --recurse-submodules <repositooriumi-aadress>`. Kui repositoorium on juba kloonitud, käivita selles `git submodule update --init`.

## Testpüsivara kompileerimine

Vaja on AVR-GCC tööriistu (`avr-gcc`, `avr-objcopy` ja `avr-size`). Näiteks prototüübi püsivara kompileerimiseks käivita repositooriumi juurkaustas PowerShellis:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\test_firmware_and_logs\attiny88\prototype\build.ps1 -ToolchainBin C:\avr-gcc\bin
```

Põhiplaadi testpüsivara jaoks kasuta sama käsku failiga `attiny88\mainboard\build.ps1`. Muuda `-ToolchainBin` väärtus enda AVR-GCC `bin`-kausta asukohaks. Ehitusskript loob `build/charger.hex` faili ega muuda ATtiny fuse-bitte. Mõlemad testpüsivarad on koostatud ATtiny88 1 MHz taktsageduse jaoks.

## Programmeerimine ja logimine

Ava [`arduino-isp.ino`](test_firmware_and_logs/nano-isp/arduino-isp.ino) Arduino IDE-s ja laadi see Nano peale. Nano toimib STK500v1 programmeerijana kiirusega 19200 baud ning edastab ATtiny diagnostika Nano D12/MISO liinilt arvutisse. ACS711 vooluanduri kasutamisel ühendatakse selle analoogväljund Nano A0 sisendiga.

Kompileeritud püsivara saab ATtiny88-le laadida `avrdude` abil. Näide prototüübi jaoks repositooriumi juurkaustast:

```text
avrdude -p t88 -c stk500v1 -P COM8 -b 19200 -U flash:w:test_firmware_and_logs/attiny88/prototype/build/charger.hex:i
```

Asenda `COM8` enda Nano pordiga. ISP ühendused, sihtplaadi toide ja Nano 5 V ning ATtiny 3,3 V loogikatasemed peavad vastama kasutatavale ühendusele.

Mõõteridade kuvamiseks ja salvestamiseks käivita Windowsis [`open-charger-log.cmd`](test_firmware_and_logs/logger/open-charger-log.cmd). Käivitaja küsib Nano COM-porti; logi salvestatakse automaatselt `test_firmware_and_logs/logs/` kausta.
