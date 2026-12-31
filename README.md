StarStruck -- An IOS Reimplementation
===

* Copyright (c) 2008, 2009 Team Twiizers
* Copyright (c) 2021 DacoTaco

StarStruck is an IOS reimplementation intended to learn about IOS/Starlet.  
It is based on mini, a bare-bones IOS replacement by Team Twiizers.  
It's goal is to fully replace IOS one day, but we are far away from our goal.  
StarStruck also has a goal to allow modules to be modular and replacable.  
This would allow certain modules to be able to be replaced by others.  
(e.g. ISFS module to be replaced with EmuNand)  
  
Please feel free to add code to fill in gaps in the functionality.  
As it stands, it's useful for low-level system access as it allows the PPC to have full access to the Wii's hardware.  

Building & testing
===

`make` builds everything with devkitARM and devkitPPC. The result starts HBC, with `make CHAINLOAD=0` StarStruck keeps running and ES starts the system.  
The network modules (NCD, KD, SO, SSL, WL and WD) are not finished, the kernel only contains them with `make PLACEHOLDERS=1`.  
`make -C tests` runs the tests of the kernel and the modules on the build machine, that also needs a C compiler and Python 3.  
