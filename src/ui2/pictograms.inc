            // V7's icons: cases of Pictogram's switch (ui/pictogram.cpp)
            case Pict::Source:
                polyline({at(2, 8), at(12, 3), at(22, 8), at(12, 13)}, true);
                polyline({at(2, 13), at(12, 18), at(22, 13)});
                break;
            case Pict::Alert:
                polyline({at(12, 3), at(22, 21), at(2, 21)}, true);
                line(12, 10, 12, 15);
                line(12, 17.8f, 12, 18.2f);
                break;
            case Pict::Bolt:
                filled({at(13, 2), at(11, 10), at(4, 14)});
                filled({at(4, 14), at(11, 10), at(13, 10), at(11, 14)});
                filled({at(13, 10), at(20, 10), at(11, 22), at(11, 14)});
                break;
            case Pict::Peers:
                ring(9, 8, 3.4f);
                arc(9, 20, 7, 180, 360, 8);
                arc(15.5f, 8, 3, -80, 80, 5);
                arc(14, 20, 7.5f, 292, 356, 4);
                break;
            case Pict::Ask:
                ring(12, 12, 10);
                arc(12, 9.6f, 2.8f, 180, 400, 8);
                line(12, 12.6f, 12, 14);
                line(12, 17, 12, 17.4f);
                break;
            case Pict::Link:
                arc(8.2f, 15.8f, 4.4f, 45, 265, 9);
                arc(15.8f, 8.2f, 4.4f, 225, 445, 9);
                line(9.5f, 14.5f, 14.5f, 9.5f);
                break;
            case Pict::Compass:
                ring(12, 12, 10);
                polyline({at(16, 8), at(13.5f, 13.5f), at(8, 16), at(10.5f, 10.5f)}, true);
                break;
            case Pict::Sliders:
                line(3, 6, 12, 6);
                line(16, 6, 21, 6);
                line(14, 4, 14, 8);
                line(3, 12, 6, 12);
                line(10, 12, 21, 12);
                line(8, 10, 8, 14);
                line(3, 18, 14, 18);
                line(18, 18, 21, 18);
                line(16, 16, 16, 20);
                break;
            case Pict::Disc:
                ring(12, 12, 10);
                ring(12, 12, 2);
                break;
            case Pict::Usb:
                line(12, 3, 12, 22);
                polyline({at(9, 6), at(12, 3), at(15, 6)});
                polyline({at(12, 16), at(7, 13), at(7, 10)});
                polyline({at(12, 14), at(17, 11), at(17, 8)});
                break;
            case Pict::Net:
                arc(12, 17, 13, 218, 322, 9);
                arc(12, 18, 8.5f, 218, 322, 7);
                arc(12, 19, 4, 218, 322, 5);
                line(12, 20, 12, 21);
                break;
            case Pict::Film:
                polyline({at(4, 3), at(20, 3), at(20, 21), at(4, 21)}, true);
                filled({at(10, 9), at(15, 12), at(10, 15)});
                break;
            case Pict::List:
                for (float y: {6.0f, 12.0f, 18.0f}) {
                    line(8, y, 21, y);
                    line(3, y, 4, y);
                }
                break;
            case Pict::More:
                for (float x: {4.0f, 12.0f, 20.0f}) {
                    line(x - 0.6f, 12, x + 0.6f, 12);
                }
                break;
