#!/bin/sh
# test_pss.sh TEST_PSS - RSA-PSS signatures by OpenSSL: good ones taken, and
# none that is not of this hash, by this key, with a salt as long as the hash
T=$1; D=`mktemp -d`; fails=0; runs=0
want() { runs=`expr $runs + 1`; [ $1 = $2 ] || { fails=`expr $fails + 1`; echo "FAIL pss $3"; }; }
for bits in 2048 2047 2046 2042 2041 1031 3072 4096
do
	openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:$bits -out $D/k 2>/dev/null
	n=`openssl rsa -in $D/k -noout -modulus | sed 's/.*=//'`
	[ `expr ${#n} % 2` = 0 ] || n=0$n
	# (OpenSSL's key may be a bit shorter than asked for)
	real=`openssl rsa -in $D/k -noout -text | sed -n 's/.*(\([0-9]*\) bit.*/\1/p' | head -1`
	for h in sha256 sha384 sha512
	do
		[ $bits = 1031 -a $h = sha512 ] && continue
		echo "$bits $h" | openssl dgst -$h -binary > $D/h
		hv=`od -An -v -tx1 $D/h | tr -d ' \n'`
		for salt in digest max 0
		do
			openssl pkeyutl -sign -inkey $D/k -in $D/h -pkeyopt digest:$h \
				-pkeyopt rsa_padding_mode:pss -pkeyopt rsa_pss_saltlen:$salt -out $D/s 2>/dev/null
			s=`od -An -v -tx1 $D/s | tr -d ' \n'`
			$T $real $h $hv $n $s; r=$?
			if [ $salt = digest ]
			then
				want $r 0 "$bits $h"
				# another hash; a byte of the signature changed; PKCS#1
				bad=`echo $hv | sed 's/^./0/;t'`; [ $bad = $hv ] && bad=`echo $hv | sed 's/^./1/'`
				$T $real $h $bad $n $s; want $? 1 "$bits $h other hash"
				b=`echo $s | cut -c1-40``echo $s | cut -c41 | tr '0-9a-f' '1-9a-f0'``echo $s | cut -c42-`
				$T $real $h $hv $n $b; want $? 1 "$bits $h changed"
				openssl pkeyutl -sign -inkey $D/k -in $D/h -pkeyopt digest:$h -out $D/s
				$T $real $h $hv $n `od -An -v -tx1 $D/s | tr -d ' \n'`; want $? 1 "$bits $h pkcs1"
			else
				want $r 1 "$bits $h salt $salt"
			fi
		done
	done
done
rm -rf $D
echo "pss: `expr $runs - $fails`/$runs passed"
[ $fails = 0 ]
