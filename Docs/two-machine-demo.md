# Demonstrate FlightTicket across two Windows systems

Run the **server on your Windows laptop** and the **client inside a Windows virtual machine (VM)**. You will show the same TCP connection from both operating systems, search for a flight, and match the reply to the request in the server log. Allow time for the Windows guest installation before demo day.

This demonstrates communication between two operating systems with separate network addresses on one physical laptop. If your instructor requires two physical devices, use a friend's Windows laptop for the client. Start at step 1, skip step 2, transfer the client with a USB drive in step 4, and follow the same remaining steps. [Written project requirements](topic.md)

## 1. Build the programs on the server laptop

1. Open File Explorer in your **FlightTicket repository root**, where you can see the `code` and `Docs` folders. Type `powershell` in the Explorer address bar and press Enter. This starts PowerShell in the right directory, even if your previous terminal was deep inside `runtime`.
2. Run the block below. If both programs already exist and are current, you can skip the build. For a fresh build you need MinGW-w64 GCC available in this shell. [Project build instructions](../code/README.md#build-on-windows)

   ```powershell
   Test-Path .\code\build.c
   New-Item -ItemType Directory -Force .\code\build | Out-Null
   gcc -std=c11 -Wall -Wextra code/build.c -o code/build/flight_build.exe -lbcrypt
   .\code\build\flight_build.exe
   Get-Item .\code\build\shared-demo\flight_server.exe, .\code\build\shared-demo\flight_client.exe
   ```

3. The first line should return `True`. The last line should list both executables. Prepare a folder containing just the program your teammate or VM will run:

   ```powershell
   New-Item -ItemType Directory -Force .\code\build\client-transfer | Out-Null
   Copy-Item .\code\build\shared-demo\flight_client.exe .\code\build\client-transfer\
   (Resolve-Path .\code\build\client-transfer).Path
   ```

   Keep the printed folder path for step 4. The checked Windows build imports system DLLs only. The guest does not need the source tree, a compiler or the SQLite database.

## 2. Create the client VM in VirtualBox

These steps assume an x64 Windows laptop. If you already have a working Windows VM, go directly to step 3 below to configure its network.

1. Install VirtualBox on the **host**. Download the Windows hosts installer, run it, and keep the networking components enabled. Download the Windows 11 **x64 ISO** for the guest. [VirtualBox downloads](https://www.virtualbox.org/wiki/Downloads) · [Microsoft Windows ISO](https://www.microsoft.com/en-us/software-download/windows11)
2. Open **VirtualBox Manager → New**. Name the VM `FlightTicket-Client`, choose the downloaded ISO, and select the Windows 11 64-bit guest type. For a manual installation, disable *unattended installation* if offered. Assign at least 4 GB of RAM, two virtual CPUs and a 64 GB virtual disk, leaving enough resources for the host. Keep the Windows 11 preset's EFI and TPM 2.0 settings. Finish the wizard. [Oracle VM creation guide](https://docs.oracle.com/en/virtualization/virtualbox/7.2/user/create-vm.html)
3. With the VM powered off, select it and open **Settings → Network → Adapter 1**. Enable the adapter, select **Bridged Adapter** (also called **Bridged Network**), then choose the host's active physical Wi-Fi or Ethernet adapter by name. Enable **Cable Connected** and click **OK**. For two physical laptops, connect both to the same LAN. [Oracle networking guide](https://docs.oracle.com/en/virtualization/virtualbox/7.2/user/networkingdetails.html)
4. Click **Start**. For a new VM, follow Windows Setup inside its window, choose the virtual disk as the installation target, and complete setup until the Windows desktop opens. The VM window is now your **client computer**. For an existing installed VM, simply sign in.

## 3. Identify both computers

Open PowerShell **on the host** and then **inside the VM**. Run these commands in each:

```powershell
hostname
ipconfig
```

Write down the IPv4 address of the connected adapter on each system. With bridged networking, use the host's active Wi-Fi/Ethernet address and the guest's Ethernet address. With two physical laptops, use the active LAN adapter on each. Leave both windows visible for your presentation.

| Role | Example only | Where you use the actual address |
|---|---|---|
| Server laptop | `192.168.1.20` | Server bind address and client destination |
| Client VM or second laptop | `192.168.1.35` | Firewall rule and evidence of the connection's source |

You should have **two different addresses**. An address starting with `169.254.` commonly means the adapter did not obtain a DHCP lease. See troubleshooting below. Using `127.0.0.1` inside the VM connects it back to itself.

## 4. Transfer the client executable

**VirtualBox guest**

1. In the running VM window, choose **Devices → Insert Guest Additions CD Image**. Inside the guest, open **File Explorer → This PC**, open the virtual CD, run `VBoxWindowsAdditions.exe`, approve the guest installation, then restart the guest.
2. In the VM window choose **Devices → Shared Folders → Shared Folders Settings**. Add the host folder whose full path step 1 printed. Set **Folder Name** to `flightclient`, select **Read-only** and save. [Oracle Guest Additions and shared folders](https://docs.oracle.com/en/virtualization/virtualbox/7.2/user/guestadditions.html)
3. In **guest PowerShell**, copy the executable into a local folder. Run it from that local copy during the demo:

   ```powershell
   $clientDir = Join-Path $env:USERPROFILE 'FlightTicketClient'
   New-Item -ItemType Directory -Force $clientDir | Out-Null
   Copy-Item '\\vboxsvr\flightclient\flight_client.exe' $clientDir
   Set-Location $clientDir
   Get-Item .\flight_client.exe
   ```

**Physical second laptop:** copy `flight_client.exe` from the transfer folder to a USB drive. On the client laptop create a folder named `FlightTicketClient` under your user folder, paste the executable there, open that folder in Explorer, and type `powershell` in the address bar.

## 5. Allow the connection and start the server

1. On the **server laptop**, open Start, search **PowerShell**, choose **Run as administrator**, and run the following. Enter the actual addresses from step 3 when prompted. This allows one inbound TCP port from the client to the server address:

   ```powershell
   $serverIP = Read-Host 'IPv4 address of the server laptop'
   $clientIP = Read-Host 'IPv4 address of the client VM or second laptop'
   New-NetFirewallRule -Name 'FlightTicketDemo9001' -DisplayName 'FlightTicket demo TCP 9001' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 9001 -LocalAddress $serverIP -RemoteAddress $clientIP -Profile Any
   ```

2. Return to the **ordinary host PowerShell in the repository root** from step 1. Stop any other FlightTicket server using this database, then start the server from the standard runtime directory. The executable and database paths are resolved before starting, so there is no need to count how many directories to go back:

   ```powershell
   Set-Location -LiteralPath (git rev-parse --show-toplevel)
   $serverIP = Read-Host 'IPv4 address of the server laptop'
   $serverExe = (Resolve-Path .\code\build\shared-demo\flight_server.exe).Path
   New-Item -ItemType Directory -Force .\code\runtime | Out-Null
   Set-Location .\code\runtime
   & $serverExe $serverIP 9001 flight.db
   ```

3. Wait for **Flight server listening on** followed by your server IP and `9001`. Leave this terminal running. On first start, the server creates and seeds `flight.db`. Subsequent starts from this folder reuse it. The server also writes `flight.log` here.

## 6. Connect and search from the client

1. In **client PowerShell** from step 4, enter the **server's** address:

   ```powershell
   $serverIP = Read-Host 'IPv4 address of the server laptop'
   Test-NetConnection -ComputerName $serverIP -Port 9001
   ```

   Look for `TcpTestSucceeded : True`. This is a connectivity check. The next command opens the actual application connection.

2. Launch the client and leave it open:

   ```powershell
   .\flight_client.exe $serverIP 9001
   ```

3. Choose **1. Search flights**. Enter the following answers, pressing Enter after each:

   | Prompt | Input |
   |---|---|
   | Origin | `HAN` |
   | Destination | `SGN` |
   | Departure date | `2027-01-15` |
   | Passengers | `1` |
   | Seat class | `1` for Economy |

   Before those departures, a fresh demo database returns `HAN-SGN-AM-2027-01-15` at **1,650,000 VND** and `HAN-SGN-PM-2027-01-15` at **1,250,000 VND**. Search filters past departures using the server clock. If presenting later, pick a future seeded date through February 28, 2027. Beyond that window, add future timetable data first. [Seed data and dates](../code/db/README.md#what-gets-initialized)

## 7. Show the evidence to your instructor

1. Put the **server log** and the **client's search results** side by side. Show the two hostnames and IPs you recorded in step 3.
2. In the server terminal find `SEARCH_FLIGHTS`. The incoming line should identify the actual client IP and its temporary port. The outgoing line should show the endpoints reversed. For example:

   ```text
   <client> 192.168.1.35:53142 -> <server> 192.168.1.20:9001 type=SEARCH_FLIGHTS
   <server> 192.168.1.20:9001 -> <client> 192.168.1.35:53142 type=SEARCH_FLIGHTS_RESP
   ```

   Your client port will vary. Match the JSON `id` in the request and reply. Point out the route and flight IDs in the reply, then show those same results inside the VM.
3. While the client remains at its menu, open **another PowerShell on the host** and inspect the established socket:

   ```powershell
   Get-NetTCPConnection -LocalPort 9001 -State Established |
       Select-Object LocalAddress, LocalPort, RemoteAddress, RemotePort, OwningProcess
   ```

   The local address should be the server IP and the remote address should be the VM IP. The remote port should match the server log. Capture this view and the application exchange. A port test alone proves reachability. The matching search response demonstrates that FlightTicket handled the request.

## 8. Stop or repeat the demo

Choose **0. Exit** on the client and press **Ctrl+C** in the server window. Keep `flight.db` and `flight.log` for repeat runs and evidence. To start again from the same server PowerShell window, run `& $serverExe $serverIP 9001 flight.db` again. When finished, remove the rule in **administrator PowerShell on the host**:

```powershell
Remove-NetFirewallRule -Name 'FlightTicketDemo9001'
```

## Troubleshooting

| What you see | What to do |
|---|---|
| PowerShell cannot find the executable | On the host, reopen PowerShell from the repository root and repeat step 1. On the guest, open PowerShell from the folder containing the copied executable. |
| The VM has a `169.254.*` address, or campus Wi-Fi isolates clients | Shut down the VM. In VirtualBox Manager open **Tools → Network** (Network Manager), select **Host-only Networks**, create an adapter and enable its DHCP server. In VM **Settings → Network**, choose **Host-only Adapter** and select that adapter. Start the VM and repeat step 3 using the host's **VirtualBox host-only adapter** IPv4 and the guest's IPv4. Remove the old demo firewall rule and repeat steps 5–7 with these addresses. This gives the host and guest a private network on the laptop. [Oracle host-only networking](https://docs.oracle.com/en/virtualization/virtualbox/7.2/user/networkingdetails.html) |
| `TcpTestSucceeded : False` | On the host run `Get-NetTCPConnection -State Listen -LocalPort 9001`. Check the listener's address against the client's destination. Recheck the guest IP against the firewall rule, especially after changing networks. |
| Server reports an address or port error | Enter an IP assigned to the host. If another server already owns port 9001, stop that instance from its terminal, or choose a different port consistently in the server command, client command and firewall rule. |
| The shared folder cannot be found | Verify the share is named `flightclient`, Guest Additions finished installing, and the guest restarted. In guest Explorer, open `\\vboxsvr\flightclient` directly. |
| Search returns no flights | Check the date on the **server**, the route, cabin, passenger count and database path. An empty application reply confirms the TCP exchange succeeded. |
