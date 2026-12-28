ESP8266 Web-Server for Nixie based clocks
==========

This is a web-server for the Nixie based clocks. An additional PCB can be added that contains a 8-pin interface for the ESP8266 and uses the UART (TX and RX, 57600,N,8,1) to send commands to and from the Nixie clock.

This web-server contains the following features:
- A Wifi-Manager that displays a sorted list of all Wifi-stations found.
- A main-page with ... . It also shows the ... .
- A profile page containing Profile data (10 setpoint temperatures and 9 durations in hours) where the profile data can be adjusted. There are a total of 6 profiles available.

Software Development Environment
-----------
- Visual Studio Code with PlatformIO

In order to program the ESP8266, you need to have a ESP8266 programmer with two switches added, one for Reset and one for Program (connected to GPIO0).

Versions
--------
