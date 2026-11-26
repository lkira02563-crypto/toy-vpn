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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

const uint8_t secret[] = "hello";
void xor_encryption(uint8_t *buf, int size_buf) {
  size_t size = sizeof(secret) - 1;
  for (int i = 0; i < size_buf; i++) {
    buf[i] ^= secret[i % size];
  }
}

volatile sig_atomic_t running = 1;

void signal_handler(int sig) {
  (void)sig;
  running = 0;
}

int tun_fd_open(char *dev) {
  struct ifreq ifr = {0};
  int tapfd = open("/dev/net/tun", O_RDWR);

  if (tapfd < 0) {
    perror("open /dev/net/tun");
    return -1;
  }
  ifr.ifr_flags = IFF_NO_PI | IFF_TUN;
  strncpy(ifr.ifr_name, dev, IFNAMSIZ - 1);
  if (ioctl(tapfd, TUNSETIFF, (void *)&ifr) < 0) {
    perror("ioctl TUNSETIFF");
    close(tapfd);
    return -1;
  }
  return tapfd;
}
extern unsigned int if_nametoindex(const char *ifname);

int main(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr,
            "usage: %s <tun name> <local udp ip> <peer udp ip> [port]\n",
            argv[0]);
    return -1;
  }
  int udp = socket(AF_INET, SOCK_DGRAM, 0);
  if (udp < 0) {
    perror("socket");
    return -1;
  }
  int port = (argc > 4) ? atoi(argv[4]) : 5555;
  int tun_fd = tun_fd_open(argv[1]);
  if (tun_fd < 0) {
    close(udp);
    return -1;
  }
  struct sockaddr_in local = {0}, peer = {0};
  local.sin_family = AF_INET;
  local.sin_port = htons(port);
  peer.sin_family = AF_INET;
  peer.sin_port = htons(port);
  if (inet_pton(AF_INET, argv[2], &local.sin_addr) != 1 ||
      inet_pton(AF_INET, argv[3], &peer.sin_addr) != 1) {
    fprintf(stderr, "inet_pton issue\n");
    close(udp);
    close(tun_fd);
    return -1;
  }

  int check = bind(udp, (struct sockaddr *)&local, sizeof(local));
  if (check < 0) {
    perror("bind");
    close(udp);
    close(tun_fd);
    return -1;
  }
  signal(SIGHUP, signal_handler);
  signal(SIGINT, signal_handler);
  signal(SIGTERM, signal_handler);

  uint8_t buffer[2048];
  struct pollfd fds[2] = {{.fd = tun_fd, .events = POLLIN},
                          {.fd = udp, .events = POLLIN}};

  while (running) {
    if (poll(fds, 2, 1000) < 0) {
      if (errno == EINTR)
        continue;
      perror("poll");
      break;
    }

    if (fds[0].revents & POLLIN) {
      int bytes = read(tun_fd, buffer, sizeof(buffer));
      if (bytes > 0) {
        xor_encryption(buffer, bytes);
        if (sendto(udp, buffer, bytes, 0, (struct sockaddr *)&peer,
                   sizeof(peer)) < 0) {
          perror("sendto");
        }
      } else if (bytes < 0 && errno != EINTR && errno != EAGAIN) {
        perror("read");
      }
    }
    if (fds[1].revents & POLLIN) {
      int n = recvfrom(udp, buffer, sizeof(buffer), 0, NULL, NULL);
      if (n > 0) {
        xor_encryption(buffer, n);
        if (write(tun_fd, buffer, n) < 0) {
          perror("write");
        }
      } else if (n < 0 && errno != EINTR && errno != EAGAIN) {
        perror("recvfrom");
      }
    }
  }

  close(udp);
  close(tun_fd);

  return 0;
}
