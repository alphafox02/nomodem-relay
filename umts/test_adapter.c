// SPDX-License-Identifier: AGPL-3.0-or-later
/* Two sensor sockets, the same adapter as the firmware, no board or cell. */
#include <assert.h>
#include <stdio.h>
#define CONFIG_LTE_RELAY_PORT 0
#define CONFIG_LTE_RELAY_WIRED_ADDRESS "127.0.0.1"
#include "main/adapter.c"

int main(void)
{
	uint8_t data[LAB_REPLY_MAX+1] = {0}, reply[LAB_REPLY_MAX+1];
	for (unsigned i=0; i<sizeof data; i++) data[i]=(uint8_t)(i*37);
	assert(!lab_wired_start());
	assert(!lab_wired_arm());
	assert(lab_wired_arm()==-EBUSY);
	struct sockaddr_in dest;
	socklen_t size=sizeof dest;
	assert(!getsockname(fd,(struct sockaddr *)&dest,&size));
	int sensors[2];
	for (unsigned i=0;i<2;++i) {
		sensors[i]=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
		assert(sensors[i]>=0);
		assert(!connect(sensors[i],(struct sockaddr *)&dest,sizeof dest));
		struct timeval tv={.tv_sec=1};
		assert(!setsockopt(sensors[i],SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv));
	}
	assert(send(sensors[0],data,0,0)==0);
	assert(send(sensors[0],data,53,0)==53);
	assert(send(sensors[0],data,129,0)==129);
	for (unsigned i=1;i<=LAB_SENSOR_MAX;++i) {
		int s=sensors[i%2];
		assert(send(s,data,i,0)==(int)i);
		if (i==1) {
			assert(lab_wired_prime()==1);
			assert(lab_wired_prime()==-EBUSY);
			assert(lab_wired_send(data,1)==-ENOTCONN);
			assert(lab_wired_read(reply,0)==-EINVAL);
		}
		assert(lab_wired_read(reply,sizeof reply)==(int)i);
		assert(!memcmp(data,reply,i));
		assert(lab_wired_read(reply,sizeof reply)==-EBUSY);
		assert(lab_wired_send(data,sizeof data)==-EINVAL);
		assert(!lab_wired_send(data,LAB_REPLY_MAX));
		assert(lab_wired_send(data,1)==-ENOTCONN);
		assert(recv(s,reply,sizeof reply,0)==LAB_REPLY_MAX);
		assert(!memcmp(data,reply,LAB_REPLY_MAX));
	}
	/* A new sender arrives while the old bearer is closing. Its datagram
	 * stays in the socket queue until the next access starts. */
	assert(send(sensors[0],data,12,0)==12);
	assert(lab_wired_read(reply,sizeof reply)==12);
	assert(send(sensors[1],data+12,19,0)==19);
	assert(lab_wired_prime()==-EBUSY);
	assert(!lab_wired_send(reply,12));
	assert(recv(sensors[0],reply,sizeof reply,0)==12);
	assert(lab_wired_prime()==19);
	assert(lab_wired_read(reply,sizeof reply)==19);
	assert(!memcmp(reply,data+12,19));
	assert(!lab_wired_send(reply,19));
	assert(recv(sensors[1],reply,sizeof reply,0)==19);
	assert(!memcmp(reply,data+12,19));
	assert(lab_wired_read(reply,sizeof reply)==0);
	lab_wired_close();
	assert(lab_wired_read(reply,sizeof reply)==-ENOTCONN);
	assert(!lab_wired_arm());
	lab_wired_close();
	close(sensors[0]); close(sensors[1]);
	puts("PASS two senders, 52 payload sizes, bad lengths, busy, idle and reopen");
}
