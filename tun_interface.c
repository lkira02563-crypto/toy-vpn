#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_ether.h>
#include <linux/if_tun.h>
#include <netinet/in.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

volatile sig_atomic_t running = 1;

int tun_fd_open(char *dev) {
  struct ifreq ifr = {0};
  int tapfd = open("/dev/net/tun", O_RDWR);

  if (tapfd < 0) {
    perror("open /dev/net/tun");
    return -1;
  }
  ifr.ifr_flags = IFF_NO_PI | IFF_TUN;
  strncpy(ifr.ifr_name, dev, IFNAMSIZ - 1);
  int check_ioctl_value = ioctl(tapfd, TUNSETIFF, (void *)&ifr);
  if (check_ioctl_value < 0) {
    perror("ioctl TUNSETIFF");
    close(tapfd);
    return -1;
  }
  return tapfd;
}
void signal_handler(int sig) {
  (void)sig;
  running = 0;
}

int set_ip_to_interface_tap(char *dev, char *ip) {
  struct ifreq ifr;
  struct sockaddr_in addr, mask;
  int fd = socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return -1;

  memset(&ifr, 0, sizeof ifr);
  memset(&addr, 0, sizeof addr);
  memset(&mask, 0, sizeof mask);
  strncpy(ifr.ifr_name, dev, IFNAMSIZ - 1);

  addr.sin_family = AF_INET;
  if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
    fprintf(stderr, "invalid ip: %s\n", ip);
    close(fd);
    return -1;
  }
  memcpy(&ifr.ifr_addr, &addr, sizeof addr);
  if (ioctl(fd, SIOCSIFADDR, &ifr) < 0) { // 1. the IP
    close(fd);
    return -1;
  }

  mask.sin_family = AF_INET;
  inet_pton(AF_INET, "255.255.255.0", &mask.sin_addr);
  memcpy(&ifr.ifr_netmask, &mask, sizeof mask);
  if (ioctl(fd, SIOCSIFNETMASK, &ifr) < 0) { // 2. the mask
    close(fd);
    return -1;
  }

  close(fd);
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: %s <tun name> <ip to assign>\n", argv[0]);
    return 1;
  }

  char name[IFNAMSIZ] = {0};
  int tun_fd = -1;
  strncpy(name, argv[1], IFNAMSIZ - 1);
  tun_fd = tun_fd_open(name);
  if (tun_fd < 0) {
    fprintf(stderr, "issue at opening tun_fd (are you root?)\n");
    return -1;
  }
  if (set_ip_to_interface_tap(name, argv[2]) < 0) {
    perror("issue at setting ip address");
    close(tun_fd);
    return -1;
  }
  if (ioctl(tun_fd, TUNSETPERSIST, 1) < 0) {
    perror("ioctl TUNSETPERSIST");
    close(tun_fd);
    return -1;
  }
  printf("%s interface was set successfully\n", name);
  close(tun_fd);

  return 0;
}
