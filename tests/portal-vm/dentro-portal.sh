echo "bus=$DBUS_SESSION_BUS_ADDRESS tema=$QT_QPA_PLATFORMTHEME gtk=$GTK_USE_PORTAL"
gdbus call --session --dest org.freedesktop.DBus --object-path /org/freedesktop/DBus --method org.freedesktop.DBus.ListActivatableNames
gdbus monitor --session --dest org.freedesktop.portal.Desktop > /tmp/mon 2>&1 &
sleep 2
gdbus call --session --dest org.freedesktop.portal.Desktop --object-path /org/freedesktop/portal/desktop --method org.freedesktop.portal.FileChooser.$1 "" "Titulo" "{'handle_token': <'t1'>, 'current_name': <'salvo.txt'>}"
sleep 5; cat /tmp/mon
f=$(sed -n "s|.*file://\([^']*\)'.*|\1|p" /tmp/mon | head -1); echo "f=$f"
if [ "$1" = OpenFile ]; then cat "$f"; else printf 'salvo pela caixa\n' > "$f.tmp" && mv "$f.tmp" "$f" && echo SALVOU; ls -la "$(dirname "$f")"; sleep 3; fi
kill %1
