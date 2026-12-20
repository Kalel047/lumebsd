echo "args: $*"
cat "$1"; ls -l "$1"
printf 'novo da caixa\n' > "$1.t" && mv "$1.t" "$1" && echo TROCOU
head -c 4 "$2"; echo; echo x >> "$2" && echo ESCREVEU-GRANDE
cat "$3" 2>&1 | head -1
ls /home/kalel
mount -p | grep -c lume-docs
sleep 3
