#!/usr/bin/env python3
"""Fixed local test: no user files, no generated or downloaded codecs, no audio I/O."""

import base64
import hashlib
import os
from pathlib import Path
import platform
import stat
import subprocess
import sys
import tempfile


# Offline sine/two-tone inputs previously produced with the separate frame
# probe's existing FFmpeg encoder. These are the only original media bytes.
CBR_B64 = (
    b"//uQxAAAFFSVIFW3gAshOCMbPUAABZATg4E311NnUQUxmPKxwVId1hHdUhwCYZ2KmHi5j5GZCOmMiZh4WYOBlo0wxMBbBCA1"
    b"AhguBCDQUCvT6HnOh6Hq9nj0gPGBkePKa94b9+/vv3+KUpr3pr//0pHu/w8MAPgAAeHh4eGADoAAHh4eHhgAAAAAHh4eHhgA"
    b"AAAAHh4eHhgAAAAAHh4eHhgAAAAAHh4eHhgAAAAAHh4eHhgAAO94eAQAAAAADOYs5TRjI8WGBkEMY/toBgvAKGTihcbnxcpg"
    b"0haHOMMASgcne0HoSAkmIWFAYSoTwQEVCwEBVKwM9HA4TsyP4G4hgYU0BnTCKPgZlAAYJAxQkDED0lJ9cLEgAgQGBCBsoNw2"
    b"/wbVD9gxUFoQpENW//hkUY4QWEFhyRQIoFv/5DhcwuYho5o5pNDnDnfb/8okVIqZEWIsYl0umRe//9XyLGJFS6cJ42Ol01pO"
    b"tH//WqqpPp7Kq16TLRSSMkUTFSRl///WMCEA2zAjANswfAJBMBiB9jA/QrI4H351NmSPIzH5hRcw//uSxBCD1bIJAB3ygAKh"
    b"wCAB/g059YLFMHTCTDCFQgYwkEG8MDDAsEamLpExWVCgkqTMYyDWFX2c2VwmhpGuZRAUKzM8VSZVOJjsyGdFoXERpnRd2Iai"
    b"EuzMg2IyCbM60JfUx3cZMzuy6tcjOZVWfVzXcxVMVZchSueVZzI7LZnaUm7MQ04tvdN5bMd3Z3KqRqMx1yMQsrmSRyLltNV0"
    b"jnFDAJQC0wIoCWMENBLTB9gmgxIsdfN2Y4Yzc5R2MxKAKoMItBxzBLQU04lKjiP9NVp0xECEU2cP/DlJT8/+dx1l/xrCtzDv"
    b"Pzz1Q2OZp05Z8E5Pj0+UGM5VUTPIVbeu8MbPYvVb5MxVjkTbUiJmMTySz3I1OnSqh4Xp5Z5EJUWf/d6XIFVRIx6Rzyz3ip5+"
    b"ylHbN//XWGnwvSFCU5pD+EV0eyisSpNHD3YZMCPAnjAnANMwNUFKMFmCfTDNx6Y1XjtQNTpHejC9AiU1+kjKRlNqrQ4hZzXB"
    b"rMTgBK1xp3M5NpV0cIntMmooNBH8qsV7OtFQtqjWJMrOVlYUJ3O8xL3ZNf/7ksQsA9N+AwIP8KbC1MFfwf6g2W8+dVJQcydF"
    b"Rc51k5zIxlcQsiTzsS6nSxqVLVlIREotFczo17XIYjlpkT5nZUup3K7EY5HnJV2fVlMMM+UqJudtiYhQYBsAVGBVgU5gngKU"
    b"YSeFTmKmEDBxPPu0cNQQQGKxhe50JAhqswRpqsJpdKhl8XRhSB5eBd7+Q2H9HRfNK0IEz9Tb9vyGuWhnmUi2X4HUlVyrXM86"
    b"RwLqkJd3BcW4yVh460a9qMt3fkwrjOMdrWEq7vuHipMcbXLPNS2UPuqhRi57VTM7Xdj5Yfd1dxF1q6CiLE1TJTwPRl+x1HjG"
    b"syY5z47oYzaI8Z6VvrwxJSL26y1osVTjFTAjAJ8wJkDWMDMBUTBWQowwxQfTNSj8mTUGB6cwtEI2NVKMy+WDbirOM1g16ZgE"
    b"TUknVkWkKY8ylaWA6JvqjuClZGylEhRXczoqpVUIPehGKhc2V2ayM1EtO7+KuqnZGu501kHnWrmLZ2enQpClLpq+yursYrM0"
    b"9jvc5pVVF39lM7VVlM6NdNpSXIhy2qkS/f+h8LL/+5LESgPTecECD/Cmysq9n8H+oNmSsXjD78jdVMBBAIzAsgJowUcE9MJa"
    b"CijFaR8c4y7thOJZH0TFfAt46LgE1VYc0qWY0jmMy3MEwkBJB9hjtw4KD0d6GQ/Ug4NJ4ebotoDV0lZkyPqc64PlEufIHrV2"
    b"9yPijUlVxQdDLrEV3G/F81K1dpY6aqpqlqVGzLcpzT0vEyMWOF6unq3ahfn+6QbfI0rk0OfKR47jc5Waoi96WYXc95/6Zn65"
    b"2tZZ6mpeIbhDKtHkchefTQRHOBzqMCLAoDAlANswMUFYMFICmzC8x/o08b3KNM/H0DCrAkk0usDNBLNyqA49STYBhAxSSRda"
    b"dzdyydWJA6LXdFIJCt2V88Xr6Ma1BjmVLla8XPrJjGeh2Kf9F6NkdEaq3L22ejGlKijMt9Hs5xlR7iO2gjpqi7mI6PwEWGob"
    b"EF9fLOjWu/ZJcTBOM/3OcENXQ+qck5EMBIAFDAuQI8wU4EsMJnCbzFgh3A49vjMOMAHfjFkwskwo4H6MFQBiDSFbTRSbjKwx"
    b"DCME0JDO38hunqY85+rH//uSxGkD0kk3Ag/wpsrTQB/B/o05ce8ndf++5a3+5qxzf8lnLIUCE6FMEQ1flk6lBQkSs8hMWXed"
    b"VRbIAqm8YdySkaSZOC2hI1WsKMOkgO0T2G59NQmg2gxXM2DCEYWyWnM2qmgdwmZODOC6R1fI0HJ1FFxtWczBmZrSPZzQS1O0"
    b"gypIDVNWGokbMCIAoTAjwNwwLoFfME5CpjCziCE0t/7rNJeH9zChwlgz8wTOY8N1Jc5LODYpaAxVSSdWRYItru9SwMx8yrMc"
    b"JMZ3a0zimTQxFZXY45XZXdy5cqXVkS0lZLzqqOhCGtJK+imO5NkKSW77MjKY12Lq7PZ1R1Rkazq5HZTCCUU7NsmMma3Gxfrn"
    b"ivoP3axvwOLT/l325FC/xTjiZgIYAKYFIA4GCUgephEQQIYnSMbnACXwZvoIyKYnoEsGEfg2ZgkIKuYHgCgGBxhFJgRoFaYA"
    b"wAHJDtYhuMIXm3mOz44LTa1/1KxV4xlLI/upR7cvYOMmbS7wxR66Pxj2yLL70rfIyqG8muWR9nnnaW850yY/V28yu5Cyn51w"
    b"h//7ksSMA9MtYwIP8KbKlT0gAfMN4V5dyBluTpl9jXJC4pXsNx+GXuq2r7mZoq958/dtrAQhVZc1sjeYvTAhwKAwIoDfMCzB"
    b"ZDBKArMwqkhENHu/+DRdSBwwl4JnMzs4z4LzeaKOVSc2QVQMVkkXWiuZxK6IjpSFFR1RaqgkG9XuyC6pbuNbiZXVEZzTRRvO"
    b"xBitqltNnbIxqFedsjK2zoheQ1zIUZTH4CoiY339p47CPYQGNoizawMdfZcyTaUVKqJMbShSaKI5dTyvmznva4gNHF+QCGAP"
    b"BgSICqYIMBjGDyg1ZiLwpQbkbPHG3uCnBiMoPyf2uhvSVGx42a49Bm5LGDwSoAAODQOxcw+696l1Eq9y9eilCPcfS6R9L13a"
    b"3xy/No6cTEw0S71d83NdV8bcbI3FP1Q2q5qEiLq6inv1al5r0npI96vmkt7+l+phXu3y4SomlrZxZDoaYGTB/sgkMGS0RPuJ"
    b"uAK/R2XPbQihacU5OYHtqjAcAIswHEDCMCQBOzA8QmQwi4ddM7h5AzOehzkwe0IkMgL0zmFjaxtODvD/+5LEswMS7RsCD/Cm"
    b"yosx4EX+INE1eQggiqSfmewRnS7kqsIOTM6I6mDWa3RWNOrTLdXVB7OV2qW5spH09d7tVEiw4uL2kbSocAzEJNl4QS5JykYq"
    b"4tnlBo0DC03PSJ1qg+w8KtbOly7HS0cdWZRsLtPit5FRYiBCzBEAJIwdUFNMNOCtjHhyEU8Mr7XO+fIYTHjg0Aw2UJ9MGrCD"
    b"TVZ9DTnWTMNFTCgIgSAKtjW3csS+kwu3rvdd1uG7OuZW8OXdUdO91+veckXRuMy6pdpH1euYHbp+TGTL0a7YYegnVEon4pvn"
    b"f1+9FVjIoac93LJ+k22WO/51nZZ9zJ6z0UYjmIvSdkMIwOl+11sap9grbwl+RTJo6k76NmJwx9d7eDtY85A2I/KrTXfGQi6L"
    b"3NtZ/emekQ+FU9Ei0kqV3iHSByQ2TEFNRTMuMTAwqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqjAbwIowGwDFMCJBPjA4Am8w"
    b"g0d4M3+5zDNmx1QwcgIxMUsgz0BzbZiOGN81kPQglKRead6dmYya0ghrLRmo//uSxNwD0ZDRBA/wpsMtP99B/pk5cfvRioj1"
    b"V9aXxhlt04uhKSOhDarT92TO+ikZT0V6blytmMhyrGfZ17Dzq0/GxDcxb5ILPnEn1qG6dbPb9rMCl3oimqFvt7+PvSa9Vquw"
    b"b+wUCMmCLgQZg7gJoYa2FFmPQD4R4tvXceB4PxGPShjp7NOBtFBxqO/ZpJsRlkjBhKEoUABW9rDtxui1eRyRj4vQWH1UnrDE"
    b"GhOGzb9bU6FG7FtJ5hVX4wUHrDmD5bkZUFPmFY/ihsNdxwu6CkS0l71nERUFDyxiOx0mESho5Z7iy1eRGq6LnUeOrHZkEDka"
    b"rgdRcZCy+0sYMQcwyDh4ejxsQy2aME/bVSaQwsikmlUWyi3dC5zTZCjZkUS1Othr2UUcpCmwsZpE2hilKkxBTUUzLjEwMKqq"
    b"qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqMBsAizAaQMYwH4FDMDRCdjB5h5EzRHqFMy0HbzBoQjwwY1QyDG4CycRZ"
    b"xrUbBhJUk8snwBWdOL/gKH/26gzM8qfVLqadaecUaf/7ksTlg9G5GwQP8KbLKkFfQf6g4d/UvXhLJzfv8NZ+8z3Qr57fTyKW"
    b"WF3yshWR4b5kfxv3/L/Pvw2sYLjYRwQMi7lh5sF1c69JJaJFanvYPi5NJ1ApOoMCxAFDBSAIQwi0FHMPiCtDIzSEE+Pb6BPe"
    b"XIaTIzA2Qw+cK/MHZCWzBZgkowTsPrMDBBSTAJgDAEgAqVDD3IKjTLzrr0UMwSHUcM2e2Oi5WHfROrYqxQVRd0UWY90Rx+/S"
    b"FAf/3XrrH26oNIIkGoNR6z9P6j9rz9vWSb7eRA32fLtEJ/Vn/Iw2ClJUGuQPRVVRjFjrrdJ32Cuze6gs08ui5hFRIlziZMtk"
    b"Wk5GEz9QSjNTaS5gswmd9ecyFXXcwgnhyGprozJpmkCNzM4GHA70iZlu5hslYslMQU1FMy4xMDBVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVMBrAiDAYgMkwHcFGMC+CfzBwR6YzBzssMvFHhDBeAkchbwtEDcpMOJL01sMQ4nKReaQ31RXdLWSE"
    b"V1s6TCY72U1HI6VVG3xtrfr/+5LE6wPRcWMED/Bmw2HAHwH2GfmKHR92RjPVf9n5mVSSuR92pzLVrnQmRxjucdca7x/t4X7s"
    b"VthfdWVshOt7yuZG9CgAn77oyutnFffv31SfcezeYr5zAuACkwVMBvMI0BKDD7QoEyOQegPmP5sD4Kh8wyOEM5MPkCrjBzgl"
    b"w1Tk80i/YyuUwwjDEEAMpW0hw4fjEv1rPlLzChweCxv8aO/92/Ox+QWrN/7QlN9rFJFiixKtdYkPmGMeiel4NdwZsXiG1Osl"
    b"qeXhmTDkCAtGJTvLUKpHC5LHfUSKMGJGr3LNxOizWoiVUnN5SN8HajhoeqmtJpFus+45imLYpkzdMSAkkSNNCRunDujnxXut"
    b"JHUcHJYnhxb1zAXZua9uaRcCb1SDrOOg9DteOYKcEkPaTEFNRTMuMTAwqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqMBoA"
    b"iTAXwMgwGwFLMCtChDBmB7syxvvBMrKHmzBTQlAwS6TSIDN0EE4uqjXIqDiaqJ7ZPUId2U7GpQBzt2RiFUUJXIiq1D0VWt3H"
    b"psi2//uSxOuD0ZEZBA/wpsthwR8B/pk4RjUlU9L0u1DelqopryStfdrrtSpFtZ0OqEurMyG5d6699CzGE0hEgeoJrXAYxZV+"
    b"wWAzTuOQHZaoDGCUySY3WYGGAdGCsALBhHYIWYfsEkGR8jfJ9C2lafFeOWmR3BhRh8oVCYOKEtmCfBKRghYf+YE6ComAPAGA"
    b"VAB00GBuwSCWsvEtamD4MERiB72r81BDGGHrnelmtUnV+Otnq3X1r8tIKf4MdZabs4gfbuaBpQeTbC083J8/IY5Zt5K8bvEy"
    b"fNxP+EHwhB3gZqCZBQHyPhIyKGwQ0oChcBVOWe7YUUmfVJagiefRxqa5JRND00OmjV0yzNK1pRSRPT8k90y9/HkE1Ym6aRjt"
    b"iWulY3HU+Cz5WSSh70/OBerW9UxBTUUzLjEwMFVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVTAZwIgwFgDLMBjBTDAmgosw"
    b"W8fMMoQ8RDJxR6wwSAJZMTPI0sEjdo0ONJk10JQ4nKhe6TX63NJPODpO2lYcG7cjthl37nX/Dbd/y4LUz//7ksTtg9G1YQQP"
    b"8KbDa0GfAfYZ+MjZb/3LPJPy0PqMxMXp7cJad8l0LbBF0+mrJb6Wter/p1pvd25rKfPvuh06O+hmYQ+1X+6pb/05fIje95LX"
    b"NZMDKASzBXwD8wkADqMP/CDzJChko+o+9uPkiGgjI/Qtsw+IKQMG6CWDBLQlcwPAQGMCKBUjAFwDEQAAiq7SHTDZlqctUPyk"
    b"hgDLf2L61RdkaCMZXu5OAPSnTOXIIKOXZegw1WEDDKPSZzn5IxFFyFtsGVLTHMyHkOQ3DxHTdtB9R5QqB5dJlbSKRLNxMp1U"
    b"XqBsHNAZ9gdu2TTRLSRJ084Q5b8EYzCDm4kzrOcyhvqkolE5Iwlq9tp+TJJe9CsK5pGytPOxSZcnc8XWWhl9PltCOD02rcCg"
    b"K0TgmgZMQU1FMy4xMDBVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVMBiAiTAUwMowFgFPMCHCkDBQB90yPny5MiyHvTA8"
    b"QmAx+/TT4hN4Ck46hDXocFiaqJ7ZPUIpKnXegGIax7OhRg45D7LVqtMs99WHNtv/+5LE7YPRsRsED/Bmy25BXwH0meG1Ylag"
    b"Ra36+u9OHsGvr9r6srX95XuXGp/8+V/5vl91q42wpyWlj88er/TfUX/8yFl9vM/v/vs7WwDAc6z696MDVAWDBZACQwkcDJMQ"
    b"GB0DJGRZU+vKnvPmFF0zJBgqgw98J/MGvCVzBFglgwNUQPMB1BVTAEADAQgAqhjI30ikis46q7t1/qbeFesmkph2BCCytXtQ"
    b"a7ZE70zutHXu7PtMWdNReknppNhNftpgjoHsjsJ8r/oxl3VvFnE3PD0Uj0mzUX+k35DXLJoWRVRASzyfZmIDuCagR1GCW01z"
    b"7e5PvmvSMkEUSOgXI3dB2DsmRVDmeEz3WiRQSIPuAmHlb7YFKSnUHJ0Wu6S10RPy7oUJLxI0vnrQIVxETKdqTEFNRTMuMTAw"
    b"qqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqowGECGMBMAzTATQVAwHIKVMETH6DH0vRgx5MfKMC+CaTKkGNSC43qGjjxv"
    b"NfBcaKScL3Sa+JkLYk63IFHsrv3GOyNVvViI0tG429dO//uSxO0D0XCJBA/wpstvwZ8B9JqgpEOfS5a0Zb9tLS0ZN1bWRN0Z"
    b"3d3aVaxnilqVf/GDvRL7ccKmez9PUEn6oh5cO9dHmkbuP3xdZ3y39+iuEA0/BhzRgbQDSYLWABmEmAURiBoMiZJMJpH2kyER"
    b"86wowZIeE6mHtBNhg0QSkYIGEumBcCChgMAKwYAWAZigAMoe0h4z8wfU/aKlanugX9iuvdF61sTja27e32XFOPliFZASB/Ht"
    b"AAh0sUWbGDn02MJSOJcrl9Oo8dNNJrpicCjDAuL+MEn5bizjyz9L1IjzaQ6bRWi9PJJEmg9uYHSyCKaOonGx8dLHgMDoCMLJ"
    b"HHJs4ROVRaL1vvcUUV87rf7/Sc62Sqjmttp3yiDSgeTqzYm3VT+co8ndc4srSZpKlExBTUUzLjEwMKqqqqqqqqqqqqqqqqqq"
    b"qqqqqqqqqqqqqqqqqqqqqqqqqjAXAIUwEUDMMBABUzAXQpgwOIf1Mab9aTGYh9cwIcJwM0w81WOzewLOQlg1+Dhoop5PbJ7C"
    b"Az6eV0wluT/TVhaHvnIXw+Xn/v/7ksTsg9G1GwQP8KbLZcFfAfYZ6aPdM1qc77P079b7+XGK/Pale/eo++uL8xY6V+xkvqw/"
    b"/fZuwdBX1o+/tFBo8Jr2KEf7oqL53+9l3P/Or5ZAsbthmcwOUB2CAuEwk8B9MQQBSjJMRAc+4x33PoZEVTJFAj4w9UJZMGXC"
    b"TzA6glwwJsQZMBLBWTAAgDQZAB1gG7wARLuRxss0cig0d4G5boy9Tz2wb1i+zkWOLosq117S4uzZgYPlnuQf9W+sPiye1g6M"
    b"WAK5ReSvHVDmRNshnNsmgaTuqapQyUxnZS2MFxdWWwLiVeYcsieI01KZ6USyD5VG4WfZXHyQlK30hYp70hI3T0VOYylNBWKm"
    b"ZSVsCaQJbBkqJJX0mLZINm6m1ASWp0amroa0rJ89b2QDpNVMQU1FMy4xMDBVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVTAW"
    b"QIQwD4DLMA1BVDARApswK0f8MVM9pjFGx+AwEgJ3M+RY1gRgV9jkRBNfAceKShL5yC2e52JJU7Cqa01dQ136yXd3shCKmgxG"
    b"9/PVZ7T/+5LE6oPRSIkED/Bmy2HAXwH2GfmomS21n+adEsyvmVCVZU7M7ldkjOia++rJZnIUu+zq1Hs1K0sVUR7nkeW5kvsL"
    b"SNFEjfzr3/Dmzf3NXjfS0KBIYHUBBmC5gDBhKQCkYgqCBmSbBlh9366YfSQHBGSMhA5h5wSMYMQElGBphL5gPQg4YBkCtAUA"
    b"zHAAZRduEBz9Fby3axxknGwKcvNd853FGqEo5k7byIpNRXbVYU6UcvYkRhfqtrTUP31pwRF3IaRZUWI5BW2LNfbghgtM6Z3+"
    b"ejFu3TFjS8QhCjSBTx0rs9MWs4ibUOS8AQ+nsxNEpZsRWsB65AsETJIgOZstqNqqodRmPe94ZCNw9e/16JZybyRws7GZHH4E"
    b"Mu6LHPB1TytxvkyEFnvhpElQUUoqTEFNRTMuMTAwqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqjAVAIMwDkDK"
    b"MAoBVTALQpwwHIgFMPf90zDtB+kLhPRpGPmtymRfg5GJgFgh4oqFPlI7ABpkc5ZQFoZH8qhxVUjKXTuXLrl+//uSxO4D0d2p"
    b"BA/wpstpQN8B9Jp5w3+XpcS6g+AWodTcaESS5RpZqnjHPYAWiewHdalHxYPab73JQHnsWxoAcw6w6U0HCjFK0aJQa0uFgmcp"
    b"aL1mB5gSBgvABqYSqARmILAWRknYRyffAfxn00hTpkjAOYYeOEYmC9hI5gXQS8YCuIPmALgrogAMh0AHVkdOIFg/cx+GDno4"
    b"NB52nw9fraeieut+NOVZtR2bwzuML2aXnl56ul2vLats8P72xNIB6oiv2bGIPbKotOd4OuULSDUWtjSb4U0IDzIItOjGZJjN"
    b"BTckz5YokRJe4WTTX+5UoITRxumF8XKI9XXyOgcWwZIdzcuk7VKD6ghqVGxthRHTvJPSRKqw0gbzk9x9fDstPDkTGUk8JpoF"
    b"DTSaJP8EQkxBTUUzLjEwMKqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqqjAUwIAwDADLMAbBVDADgp8wC0gIMI89"
    b"7DCGx+wwDkJ/NRSY10XAF/zkgJDsCTFJQl85BbOjM5EW5yhd6ynzjbLzTrSx6Ie+wv/7ksTqA9CsnwQP8GbDccGfAfYZ+Guk"
    b"nyKVUJMzMtU22pVZ0s5MxHqWum9GObpeMPzk37n64nfb3/xjln/yjYQ1+uPO55kUaOOMq7wQva2nGTD/mkHFtls5zA+AJswX"
    b"0BOEhK0xBkBVMk8BHj78Rvg+ngGcMkXBjzO+IaMWwkAwoSXTAuQgCwrhCBmWACFG26QXK71re7WeXLffcB6Dry2kmjYOmdfB"
    b"8amuhJqWPXBARRnKOoyptXU0mcWfUFU9afjUpKMd8drcepq9Q7qXRnEX/qDTsgxrI5NA3KUIxR9G9ZJSEy84NS+Wz9ON3uNX"
    b"jvSKGzTKb2ESNzbI98tXHms8ramj6dwjT2nJ9uJqtqMNS1ZDqd6l3Q+vx5w7VSVRffOKieXDEiTrMr9ukjVKR54wQwCICAG0"
    b"wTUJrMKjCYzEQx9UxkzqvMXuIMTEjQo0wmkFdMD1BhTBFwTMwTsBIMC3ABTAMABQwAYAEDgACll4YYXFaNYUEiYICiIrXkgQ"
    b"TFBJ10dkiDihBie9Ri0EP79RnCGRfIAyX0UqwGa5+v4/Lrv/+5LE6oPRiRkED/Cmy1pAnwH/JPHn+97fT86/51o3UMDQ/O0r"
    b"ppfofJb+vxccx35uXI+CjP8W/+vs7Aw7XH+7Q73TWzd9m1gAAAEIJAADKqEAA25hW3MHdGTjKSSVwEgBSTZxA4rsYzuH4mAY"
    b"ktpgBgCa3sSMONDaTB8QL0wMgFpMH4CZ36gE0DaT5uZMrqAy2O6WsebZZnpZnO6KbAhZjE3AZZV8dHe2WbgG5uOLnD0uZGPp"
    b"hsnGSw4YCFu//zUQMMooE0eTzSAuMIkkwaNjHoiQBmARIYvEX/+vMwjMzwOBAGTHIdMwDoIEIGDQNChiEOGEwcIwMYVC36/9"
    b"eYLAJjAQBAgVOYeDBhIBPIYVCiZRgkHGEQo+AFAhg0Jf///+YKCRhIEIiAwEGDgUEARAgYIBQQDJ1CcYHBzgsaAIIYC7gNAH"
    b"/////6gxgIDAoGIlAQAA4EDQHL2FvAwFsIWi0FKpaKuXiWimDIGQpE///////6CgOBbtKWAoDve7hZtX9IXfR/l6PaD7LW4p"
    b"iqleFQFIWOqYoSbrKUTbTo////////uSxP+AFJiJBBX0gA5TvuBjP8AA////tPZGiurG8KEtPtpqPaV7HVb061eNLUvSselg"
    b"//////6Xsqj6mL7T7AX2gZ0XScahdJl0ugJiTlVMQU1FMy4xMDBVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVUxBTUUzLjEwMFVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVf/7ksQ5A8AAAaQcAAAgAAA0gAAABFVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVU="
)
VBR_B64 = (
    b"SUQzBAAAAAAAP1RJVDIAAAATAAADVm94R2xlYW1TeW50aGV0aWMAVFNTRQAAAA4AAANMYXZmNjEuNy4xMDMAAAAAAAAAAAAA"
    b"AP/7VAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAFhpbmcAAAAPAAAAFgAAEaAANjY2NkZGRkZGTk5OTldXV1dX"
    b"X19fX2hoaGhocXFxcXl5eXl5gYGBgYmJiYmJkZGRkZmZmZmZoqKioqKrq6urs7Ozs7POzs7O2dnZ2dnf39/f5OTk5OTq6urq"
    b"7+/v7+//////AAAAAExhdmM2MS4xOQAAAAAAAAAAAAAAACQDAAAAAAAAABGgYDdQwv/71EQAAAKTCNK9PAAKRWEqZ6YAAQyk"
    b"pV/5tpIBzpiqfzsigAAl37W0AHYYabHwAkAAQAIAwD8c8v1e/fv7hgAAABnxw9/4ABn/HD//wB3mf/gb/+OAf/AMf/h4A78A"
    b"MP/oeAGfAAw9/Q8AEfAAw9/R4AI/BGHgBLv2toXr169ev/KNksEwBwAwJiOZvggCAIAg5YPh/BAENYPn8oGJTw/wcdiAH9YO"
    b"HMQA++XBwMYIA++sCBjIA+/Ahzh8AAqtPBNBuBdDAYDgYDgABFY7crpTvCDIy8BMuKVKhq0lJEZ+BgYtk1hp3+FtBbSSP4BV"
    b"C3AtxdMT3C7EiOVJJ+IySQ9hxE3/x6j1Mi8XjH/8ukiZF4vGJd/hIGhKEv8GhKEgaEotwAAAaQBMBKDwYEAYEAABeYwBAZ9R"
    b"gJeEIXmCYMCMxSYEiWf75YDUxDBgwPAIFMXECIX8ACNA4UUkRPC0EWcKCLpi3FBENHNSU/FakOHOHOJlFbK/IqRUyLxNGP/5"
    b"FSKmReLxiXf/8xUDQlCX+DQlCQNCVbYKz/AAAAAAgktyhNNSQVCNC5oqhNWs/zIXl/5RABI0AAAC41qLPu0lCamqWVYqOAQQ"
    b"FMB/A4ZCq3EX50ZCz5ygV+pil1mkg3Byb+zY8HQ2DmppLFZcxHYfccAZwBS9AO5ETLGPjgWZBqRj4ezh/4w/kvsKowns8AAA"
    b"AAAs8BGtyEWzcrRrplQnKQiVavZtVYtBzP4BWAAAABhX00cabGC15olXFK4/HsdZY78OP5L8MQL/QYMK0ekhwZH3KhBNKYGr"
    b"L9qec5zQ+q4AvQDVfRVKHVdBfaEGY50nD3uto/cYjFPh1Avd8AAAAAAGkDEb4ErJi/krClC+5ahOhZ7mOeHzXgGeAAAAGruk"
    b"20wYIRlElejgJTve6UiPUByMcCTCrxmI4Bu4i0bZbtcOOQIIsuoOmoydXnQ+d1Q3wDV3SbYyKncraXRkQGEK/b3RUGOoD8b5"
    b"FaMIq/AAAAAAZ4DTtIBuzwbBWM2CQBltFf/7dES1hzDWBtp3YAAIJOFqTu0kAQMIHU/MbwIgbgVqOAfkDCKbuInXwPmtAM8A"
    b"AAANXdIul03SRNASchhRSOvdYq+csfSS1qIHmmbgJD/gwxxRJpAA76OCANYddj/peZB8RgBXgFoOBTQI6eCOgAHIYWEZqz11"
    b"ZFYiERplpQi98AAAAABkqJbaGcJ4pIt8Wwn2W8UwSraQ3MOl9AL8AAAAMquRIEeXGjEE4XrDE4fPWesFfq9HoZl1MD1qPwkl"
    b"UQTU+gCVpK0sUSvZWjo1Vo2g+o0AzwDLHJO0evDxbUyNrEEQepY+zl/saaW2laUJ3fAAAAAAQdBwmWmdh3qCxYPalEHMT0WS"
    b"0ppOw7GsAz9AAAA2G0MHJhy5TUGBrEFwef/7NET5hzDrB1NzG8CIHuFaTgMaBwLoG1PMawIgbYVp+AxoJNY6YC+12TwLPclA"
    b"jdRWLYsOAGzvIJeoOstUoExlL5dq7tB/voFn+G1aLyox2k6QoLcKnQ0ljoUlJtWij5WlC+7wAAAAAETQaJkINTHn9usdpl3k"
    b"5WnJWrWaaGemAdZgAAAG1CwgCiN8MCCJ0P/7NET4BzDjBtTzOsCIHeFajgMvCwMQHU3MbwIgcgVqOAy8LBYjAMASW42OOSuX"
    b"zl/mIF/oJECKvEOXNR4jIFkmSIjJmMWb1vg/o8AzuDYLYiITWnw5IM7cKsQeEb9ucMRuH5y/xcIL3fAAAAAACgRHQlQjEH2g"
    b"ISqHAt2rtbjZ2zB+PwBv+AAAAwZoeJRW1v/7NET2BzDsB1LzG8CIHoFafgMaCQMUHUnMcwIgb4VpuAfoHGkAuiXIigz9h7sQ"
    b"2/8Ut81Az+EYCHMEDsTR5I2ZtA0ZqgBiJds0ecPt/AM4AvS4HQJp+nAMl4EOhGRn7O38jb/yy2q0Cd7wAAAAAGMiAzpiCx6P"
    b"LqGUKYhpOW3LeK7aYHS/gFYAAAAGdTZIIf/7RETzhzDiBtPzG8CIH2FaXgMaBwL8HU3MbwIgbwVp+AxoHKNG0HDKuoMxh9Rb"
    b"448ORuN0mdoEXjODGVrAByeDAL3BWEfwERIRItri7+B8T4BegG6m1HBIUTTsFp4DOicJf4278RuN0me1Cc3wAAAAAGLByGXm"
    b"ZR3x6xQJmX4AT0JaJjK2kB81oBngAAABu5tNpQaC2ZJdcR2KeL/CnRijOdgh2oRel//7NET9hzDqB1PzG8CIH0FqbgcaFQME"
    b"HU3MbwIgaoWqeBywZMRrzUBrYL0layNCZ4QBORENnjR9h87p7ubTaEAibqtxdKygnK/L/C1SjOf7ZKqVCczwAAAAAFjI4tOM"
    b"wzxChbo3JNgOGtNqkAty0HzWgF+AAAAG7m0XgwDoonAJWIy8nG3+N9Jp995JVkwjdf/7NET7hzDlBtRzGsAYIAFqTgcbFQLk"
    b"G1PMawIgcwWqOBxoVACgITkgVh9sGpIHpTOGqJuI2rDLC7D4nACvAMa21ZhKjsorGEWIyvIzNrjrSG3E4lS1kwnt8AAAAABC"
    b"UDAuEFqnRTTJTiRMEukramEuldWg6Y0AvwAAAAxy2k8NUf0ska4VR2GRgbXGXRW/M//7NET5BzDdBtTzENAIHeFqngA5AQL4"
    b"G1XMawIgbIVqOAfkFBqlgwrdWFQnNxEfDablrxqugKRfU+lyr5Xuw6noMcsSEEPFIdWMXWqjuMa62sQJEmx6Tj3EDO7wAAAA"
    b"AAaILVeokyYb5MiOIlFCgSaihbHXOD9fADf4AAADQrIyQmBLVNgqCqSwyI7l7AoBoP/7NET4hzDlBtRzGsCIHoFaXgMaBwMQ"
    b"HU3MbwIgbQVp+AxoJKKRWe4YVul5SWUFkijKe5QF0poAkKYavG/bwP99As/w07KApGCynUFRLpV7GictiopsHiOL1bQJzPAA"
    b"AAAAUOEZ7MBDGbPMOOZDJDmASDil7aMnDPSwGswAAADZx4AG1ELyVwXCKEqRaA+5sP/7NET3B3DnBtPzG8CIHUFajgMvCwMA"
    b"HU3MbwIgZQVqOAy8LLCucHiuL5UKzImnIwMAUHKPrND6sFAMo0A6mjjsQD+XQDO4NDsCMOx28rEKhLpJFIh+HgoSzAmK4vWk"
    b"Cf7gAAAAABoBedI8zjPpncG2O+CroZsTXw2n/aMANfAAAARilf9KuRodWgsgLWGDIv/7NET3BzDlB1PzG8CIHiFafgMaCQMY"
    b"HUvMbwIgb4VpuAxoHMTFKJE6j8XYnLpwChiflsAC3AMILIHMFQej4bCsYijAwOAA5GYboERgYlOmmYfSDgRPMD0AswRQCzB2"
    b"F8MPkT7/MFgBowaQTTAuG7MAwTbAz2GwYGANrzwDEUZ4NjYEgmLaCcSA2nMAMbRfif/7NET1B3DsB1NzG8CIHoFabgMaBwMI"
    b"HU3MbwIgZwVpeA0wLNxG5VAwfEANz0IDKEr+G3hcsdoeuHPAxjIgOG2YDOFPAx67gN4zb8iIj8RuRETuKOBprAgZhhgHJ7UB"
    b"pqpgZpcgHE6J/Lo4xpl0cY9l0DTUvAzexAOAyQDTURAzqqAN6woDTT3/yfJNEnyuif/7RET0BzDmBtTzGsiIHuFqjgcaFQLc"
    b"G1PMawIgawWqeBywZD5XAxOMgMtmADGxXAxSKAMrlYDGxPAxWIAMpk7/zEiZXRJ8rok+V0QMKB8DBoCAxGHgMKBkAIPAYhDQ"
    b"GFAqAUHgMPhYDCgT//m59E3Pom59Zu6zcBoFAYRBAGCAKBYFAYPAwGCAGCIFAYPAgAQRBYHAYNAQAwRBwO///////////Awa"
    b"AP/7NET/BzDoBtPzO8CIHwFqTkNsJwL4G0/M7wIgbwWqOB0wZACgiFAeAEFgDgiCwPAGCwCgRBQH/mEAEIgAAAAAAAAAAAKC"
    b"GLCZOEyp8JK3CItwiJCjuFE8KK1mVVhjQgaqqhPQAKAISlJ8LkjwqQBKGELUnk8aSiywp0BEiQNBUFTxYOlQWHA08FTxYOlQ"
    b"Wv/7pET9AADdBtj1YAAIJaFqbq0wASweEV356oLAioRreygAACKCp6eKgtwVflQ3wVflQ3wVflQ3wVflTvBXlTvBXlTvBX/l"
    b"FAFfQAAAKBiU+OAKcogD0iSzKzRwFBgSYc0nAgQKCoGp2czpYNahD3ngC9AMQ8FWBZUg0wPGYwZJxd7raP3GIxT4Kg+a0Qzw"
    b"AAAA1d0m2qWCGQpc9GASnu90pEeoDkY4AfO6Wruk2waKm8raW9tITCv290tEuyJxvkoOiKAK8AAAANVdIuo5vsw1InIUPE8a"
    b"z0IUFQHBBaD4fAC/AMqulZUz5UiqYh5DDAjLWeslgaxHIjTVDYawCfAAAADKrkh1HnxouSZlyoU6Ddazk4su5ATuxoOlrAL8"
    b"AyxyTtIjy5IkCFrDmQa5Wcmcw1Vlz8y5D8fADf4AAADdbBigi2YTEAluEkIiNY+wGApufkNrnfiGAJGhTzDuNcRnAoCmeX/X"
    b"WXsLUBSGBxevekfx+N6CDBjQMACQDSMCQCUXhYDAcCgB+m9MF8GMwaQVQqAMYBYCUHFQJwoAQMEFUgwAwDEGjA6AkZ+YVYlZ"
    b"hfgcmAaAcCgChYC+B9LQHKdBfEG7eBogAGPIgZEWDYUR0HzcCwMLfAsMC0IUiJR+Bf/7VET4jzKyCtH3PMAAKMFqPu2kAQAA"
    b"AaQAAAAgbIVp+AfoHIQGEwAg4o4uYLCRNwauDIwxv5BESQN0B3i5RWpDhzhliZ/0ycQQJ9MipASkRYixiXf83JwuGhPl83Jw"
    b"ipkRYixiXS6Zf+XDQny+bk4XDQny+kktFFSSS0f/5uThcNCfL5uXC4aF8vm////////lwuIF8vplwuIRptNIhoAAUpKSCj0m"
    b"iqUkJMEiVBKhch/P0NcVMaQ0GARLZNBegv/7FET5D3AAAGkAAAAIHWFajgMvCwAAAaQAAAAgZIVqOAy8LLgoYFDcQXoL8JVM"
    b"QU1FMy4xMDBVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVf/7FET7jzAAAGkAAAAIHYFaXgNMCwAA"
    b"AaQAAAAgb4VpuAxoHFVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"Vf/7FET8jzAAAGkAAAAIH0FaPgMaBwAAAaQAAAAgcgVpeAxoHFVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVf/7FET8jzAAAGkAAAAIHmFqjgH6BwAAAaQUAAAgioWpOraQBFVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVf/7dET6AAAAAGkGAAAA3m56P89QIAAA"
    b"AaQcAAAgu4ZjM55gBVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVV"
    b"VVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVVQ=="
)


SEALS = {
    "mono-cbr.mp3": (8777, "02a39307c86efe19df38e417efb4f56acba23d7e43e8bb599730222b0b8d51b4"),
    "stereo-vbr.mp3": (4585, "ab033637e4c31343e4a63babb5c6b1b99798e242e543e7c844382d66bacdd637"),
    "wrong-magic.mp3": (8777, "18d2a68dc0a5f7df749629aef3f45f3b663df731737fd95b62bb2f4762f40e25"),
    "truncated.mp3": (8776, "ecf22f516904be18cc29ebc35c227950e6cb81fd955099a99f117bdb443b5fa3"),
}
BUILD_TIMEOUT = 120
DECODE_PROCESS_TIMEOUT = 20


def check_payload(name, data):
    size, digest = SEALS[name]
    if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"fixed synthetic fixture identity mismatch: {name}")


def only_synthetic():
    mono = base64.b64decode(CBR_B64, validate=True)
    stereo = base64.b64decode(VBR_B64, validate=True)
    # Wrong magic is *not* a WAV: both negative files derive solely from the fixed
    # generated mono bytes. Neither variant is sent into a native decoder.
    files = {
        "mono-cbr.mp3": mono,
        "stereo-vbr.mp3": stereo,
        "wrong-magic.mp3": b"RIFF" + mono[4:],
        "truncated.mp3": mono[:-1],
    }
    for name, data in files.items():
        check_payload(name, data)
    return files


def require_private_directory(path):
    info = path.lstat()
    if (not stat.S_ISDIR(info.st_mode) or info.st_uid != os.geteuid()
            or stat.S_IMODE(info.st_mode) != 0o700):
        raise ValueError("temporary fixture directory is not owner-private")


def stage(directory, files):
    require_private_directory(directory)
    for name, data in files.items():
        check_payload(name, data)
        path = directory / name
        flags = os.O_RDWR | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC
        with os.fdopen(os.open(path, flags, 0o600), "w+b") as out:
            out.write(data)
            out.flush()
            out.seek(0)
            check_payload(name, out.read(SEALS[name][0] + 1))


def bounded_run(command, timeout, role, work, environment):
    try:
        subprocess.run(command, cwd=work, env=environment, stdin=subprocess.DEVNULL,
                       check=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        # subprocess.run kills/waits for its started child on this exception.
        # This is not a test of cooperative decoder cancellation.
        raise ValueError(f"{role} exceeded its outer {timeout}s process timeout") from None


def native(files):
    if (sys.platform != "darwin" or platform.machine() not in ("arm64", "aarch64")
            or platform.mac_ver()[0].split(".")[0] != "27"):
        raise ValueError("native run requires a prepared macOS 27 Apple Silicon environment")
    # Fixed suite location in its checkout and fixed SDK command; no arguments
    # or environment variables provide media, input directories, or executables.
    src = Path(__file__).resolve().parents[2]
    fixture = src / "tests" / "desktop" / "vg_apple_mp3_preview.cpp"
    compiler = Path("/usr/bin/xcrun")
    if not fixture.is_file() or not compiler.is_file():
        raise ValueError("standalone fixture source or existing xcrun was not found")
    with tempfile.TemporaryDirectory(prefix="vg-apple-mp3-", dir="/private/tmp") as temp:
        work = Path(temp)
        require_private_directory(work)
        inputs = work / "input"
        inputs.mkdir(mode=0o700)
        stage(inputs, files)
        binary = work / "vg_apple_mp3_preview"
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(("DYLD_", "LD_")) and key != "SDKROOT"}
        env["TMPDIR"] = os.fspath(work)
        bounded_run(
            [os.fspath(compiler), "--sdk", "macosx", "clang++",
             "-arch", "arm64", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
             "-DVG_APPLE_MP3_OFFLINE_FIXTURE=1", "-DVOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1",
             "-I", os.fspath(src), "-I", os.fspath(src / "core" / "dsp" / "include"),
             os.fspath(fixture), "-framework", "AudioToolbox", "-o", os.fspath(binary)],
            BUILD_TIMEOUT, "build", work, env)
        bounded_run([os.fspath(binary), os.fspath(inputs)], DECODE_PROCESS_TIMEOUT,
                    "fixture", work, env)


def main(argv):
    if argv not in ([], ["--verify-fixtures"]):
        print("usage: vg_apple_mp3_preview_runner.py [--verify-fixtures]; no input paths accepted",
              file=sys.stderr)
        return 2
    try:
        files = only_synthetic()
        if argv:
            for name, (size, sha) in SEALS.items():
                print(f"PASS synthetic identity {name} {size} bytes SHA-256 {sha}")
            print("Fixture identities only; no native compilation, decoding or timeout test.")
        else:
            native(files)
        return 0
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"FAIL {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
