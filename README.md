# TheTime
Its a small pocket watch with a tiny i2c oled screen, an attiny1616 MCU, powered by an CR2032 coin cell.
It also features a crystal so it should drift by about 1 minute a month. it should last about a year if you dont light the screen to often. this is how the UI looks like
<img width="342" height="666" alt="image" src="https://github.com/user-attachments/assets/f0294c65-0f24-40bd-b7fd-9764b4c1d797" />

Its made on a custom PCB<img width="760" height="795" alt="image" src="https://github.com/user-attachments/assets/3c575a74-5f15-41c0-8f49-57bbf614aa74" />
, that i designed myself. if you are making this project i recomend you buy the PCBs from either JLCPCB or PCBway. i bought mine from JLCPCB.
the screen is bought from aliexpress, tho you might have similar ones near you. any I2C screen with 2.54mm pitch pins should work. you might just have to tweak the enclosure and firmware a bit.
i recomend an 0.49 inch screen thats 32x64 pixels.
for all the other components like the crystal, MCU, capacitors, resistors etc i recomend LCSC, tho if you can source it localy definetely do!


as for the schematic, i made it myself with the help of Claude specificaly sonnet 5.5 (yeah i know ancient now isnt it? a whole week since 5.6 came out!)
I made the schematic and PCB in KiCAD.<img width="843" height="671" alt="image" src="https://github.com/user-attachments/assets/3c32dc6c-a43a-4a7e-a883-1349c39747a2" />


<img width="659" height="475" alt="image" src="https://github.com/user-attachments/assets/f782d11c-f635-4e0d-a92d-efc1ba42245e" />
To program it youll need an UPDI thing. just a thing that turns jumper cables into a USB.
The coin cell you will use must be with solder pins, otherwise you need to have a spot soldering station.
#requirments 
you need to know how to solder. even if you have JLCPCB assemble it for you you still need to solder the screen, and battery to it.
some items that arent in the BOM but you definetely need are: the screen, a battery, the enclosure (JLCPCB can make it for you or if you got a 3d printer make it yourself [id love to see someone CNC it!])
also the UPDI conector thingy.
