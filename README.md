# CTGP-R MSC

CTGP-R MSC (Mass Storage Class) is a custom launcher for CTGP-R that adds support for loading CTGP-R's files off a USB storage device. It works by patching IOS to catch and redirect commands directed to the SD Card. This makes it possible to use CTGP-R on a Wii Mini, or a Wii/Wii U with a broken SD Card slot.

This fork can also run the game from an image of your own Mario Kart Wii disc instead of the disc itself. Without an image it needs the disc, as before.

This project is based on [Saoirse](https://github.com/TheLordScruffy/saoirse).

## Installing

Make sure your USB device is formatted to FAT32, then follow the [guide on the ChadSoft website](https://chadsoft.co.uk/install-guide/) for regular CTGP-R, using a USB device in place of an SD Card. Download the latest release of CTGP-R MSC from here and then launch it using the Homebrew Channel. It can be installed to the Wii Menu as well just by using the regular CTGP-R channel installer. If you have already installed the regular CTGP-R channel, simply remove it and then add it again when launching through CTGP-R MSC.

## Using a disc image

Start the launcher with the argument `disc=<path>`, where the path starts with `sd:/` or `usb:/`, for example in the app's `meta.xml`:

```xml
<arguments>
  <arg>disc=sd:/wbfs/Mario Kart Wii [RMCE01]/RMCE01.wbfs</arg>
</arguments>
```

WBFS files and full ISOs work, whole or split (`.wbfs`/`.wbf1`, `.iso`/`.iso1`, `.part0.iso`/`.part1.iso`), on a FAT32 or exFAT device. WiiFlow Lite builds with game app support replace `{game}` in the argument with the path of the selected game: `disc={game}`.

If a clean IOS58 v6176 is installed in slot 200 (as for Friivolution), it's used instead of slot 58.

To get a log, put a file called `ctgpr-disc.log` with some size (16 KB is plenty) at the top of the SD card. It's overwritten in place at each start, and never grows.

## Loading bar

A loading bar is shown until CTGP-R's menu appears. While CTGP-R starts, the bar is drawn on CTGP-R's own pictures, but only while those are empty. Their usual place in memory is that of CTGP-R 1.03.1196; if an update moves them, the bar looks for them, which may take a second or two.

## License

All code in this repository is licensed under the MIT license unless stated otherwise in an individual file header. The full text of the license can be found in the 'LICENSE' file.
