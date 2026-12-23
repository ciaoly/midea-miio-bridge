import asyncio

import bleak


async def main():
    found = await bleak.BleakScanner.discover(timeout=10.0, return_adv=True)
    print("found", len(found))
    for dev, adv in list(found.values())[:30]:
        print("%-18s %4d %-28s %s %s" % (
            dev.address, adv.rssi, repr(adv.local_name)[:28],
            " ".join(adv.service_uuids or [])[:50],
            {k: v.hex() for k, v in (adv.manufacturer_data or {}).items()}))


asyncio.run(main())
